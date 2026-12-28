//=============================================================================
// debugkit_wiiu.cpp - the remote debug kit: remote console, hang watchdog and
// crash handler (platform_wiiu.h, "the remote debug kit"; docs/HARDWARE_TEST.md
// section 9; the PC side is tools/hw_*.py).
//
// Everything here is port-owned and runs beside the engine, not in it. The
// one engine-side piece is src/engine/remote_debug.cpp, which installs the
// command handler (the engine's command buffer) and the ConVars/commands.
//
// Remote console, TCP port 4406 (thread "hl2u_rcon", core 2)
//   Accepts peers in 10/8, 172.16/12, 192.168/16, 169.254/16 and 127/8 only,
//   at most kMaxClients at once. Client to console: text lines.
//     <anything else>     a console command line, queued for the main thread
//                         (pumpRemoteCommands) and logged as "HL2U: rcon: >"
//     !ping               answers "HL2U: rcon: pong"
//     !status             heartbeat ages, frame count, GPU timestamps
//     !shot [name] [tv|drc|both] [nosave]
//                         a screenshot, streamed back (screenshot_wiiu.cpp);
//                         works before the engine console exists
//     !put <bytes> <path> the next <bytes> raw bytes are a file for
//                         sd:/<path>; <path> must be under wiiu/hl2u/ and
//                         have no "..". Written as <path>.part, renamed when
//                         complete. "HL2U: rcon: put ... done" when it is.
//     !launch <path>      leave through Aroma's RPX loader with the bundle at
//                         sd:/<path> (wiiu/hl2u/*.wuhb|*.rpx or
//                         wiiu/apps/hl2u.wuhb): HL2U_RelaunchHomebrew, on
//                         the main thread
//     !quit               the normal exit to the Wii U menu, main thread
//   Console to client: every log line from the moment of connecting (the
//   same text the SD log gets), and screenshots as
//   "\x01HL2U-BLOB <bytes> <name>\n" + <bytes> raw bytes.
//
// Watchdog (thread "hl2u_watchdog", core 0, priority 1)
//   debugHeartbeat() is called once per main-thread pump: every engine frame
//   and every loading-screen update (HL2U_ProcessSystemMessages), and every
//   frame of the port's own loop (wiiu::isRunning). Armed from the first
//   heartbeat, paused while the app is in the background and during an exit.
//   No heartbeat for the hang time: "HL2U: watchdog: HANG" report (below) and
//   the main thread is left running; a heartbeat after that logs "recovered".
//   Still none at the exit time: HL2U_EmergencyExit from a thread on core 1.
//
// Crash handler (OSSetExceptionCallbackEx, all cores: DSI, ISI, program)
//   The callback copies the exception context, then points the thread at
//   CrashEntry on a private stack and returns TRUE, so the report runs as an
//   ordinary thread rather than inside the exception. It logs the report,
//   then takes the same way out as the watchdog. A second exception while
//   one is being handled goes to the OS's default (the error screen).
//
// The report ("HL2U: watchdog:" or "HL2U: crash:")
//   PC/LR/CTR/CR/MSR (+ DAR/DSISR for a crash) and r0-r31; the back chain:
//   each frame's saved LR with OSGetSymbolName's answer; an anchor line,
//   "HL2U: dbg: anchor HL2U_LogPrintf=0x...", so tools/hw_symbolize.py can
//   map addresses onto the build's .elf even if the image was moved; the GPU's
//   last submitted / retired timestamps; the last kRecentLines log lines.
//   The log goes into emergency mode first (HL2U_LogSetEmergency), and the
//   SD log is fsync'd at the end.
//=============================================================================

#include "platform_wiiu.h"

#include <coreinit/cache.h>
#include <coreinit/context.h>
#include <coreinit/core.h>
#include <coreinit/debug.h>
#include <coreinit/exception.h>
#include <coreinit/fastmutex.h>
#include <coreinit/mutex.h>
#include <coreinit/thread.h>
#include <coreinit/time.h>
#include <gx2/event.h>
#include <whb/log.h>
#include <whb/sdcard.h>

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <fcntl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#include <malloc.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <cxxabi.h>
#include <exception>
#include <typeinfo>

// HL2U: the interrupts-off slots (end of this file).
extern "C" const void* HL2U_IrqSlot(int nCore);
struct HL2UIrqView_t {
    volatile uint32_t a;
    void* volatile b;
    OSThread* volatile c;
    volatile uint32_t d, e, f;
};

namespace {

uint32_t NowMs() {
    return (uint32_t)OSTicksToMilliseconds(OSGetTime());
}

bool HasWord(const char* pszText, const char* pszWord) {
    const size_t n = strlen(pszWord);
    for (const char* p = pszText; (p = strstr(p, pszWord)) != NULL; p += n) {
        const bool bStart = p == pszText || (unsigned char)p[-1] <= ' ';
        const bool bEnd = (unsigned char)p[n] <= ' ';
        if (bStart && bEnd) {
            return true;
        }
    }
    return false;
}

//------------------------------------------------------------------------------
// Log tap: the last lines (for the reports) and the stream to rcon clients.
//------------------------------------------------------------------------------
const int      kRecentLines = 24;
const int      kRecentLen = 200;
char           g_Recent[kRecentLines][kRecentLen];
unsigned       g_nRecent = 0;            // lines ever recorded

const uint32_t kStreamRing = 256 * 1024; // power of two
char           g_Stream[kStreamRing];
uint32_t       g_nStreamHead = 0;        // bytes ever written (wraps)
OSFastMutex    g_TapMutex;
bool           g_bTapUp = false;
volatile bool  g_bTapEmergency = false;

// Dedicated SD crash/hang capture buffer: bypassed from g_LogFileMutex so any
// hang or crash flushes straight to sd:/wiiu/hl2u/hl2u_crash.txt with fsync.
char           g_CrashBuf[32 * 1024];
size_t         g_nCrashBufLen = 0;
volatile bool  g_bCrashCapturing = false;

void CrashBufBegin() {
    __atomic_store_n(&g_nCrashBufLen, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&g_bCrashCapturing, true, __ATOMIC_RELEASE);
}

void CrashBufAppend(const char* pData, size_t nLen) {
    if (!__atomic_load_n(&g_bCrashCapturing, __ATOMIC_ACQUIRE) || !pData || nLen == 0) {
        return;
    }
    const size_t nCap = sizeof(g_CrashBuf) - 1;
    size_t nCur = __atomic_load_n(&g_nCrashBufLen, __ATOMIC_RELAXED);
    while (nCur < nCap) {
        const size_t nAvail = nCap - nCur;
        const size_t nTake = nLen < nAvail ? nLen : nAvail;
        if (__atomic_compare_exchange_n(&g_nCrashBufLen, &nCur, nCur + nTake, false,
                                        __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) {
            memcpy(g_CrashBuf + nCur, pData, nTake);
            break;
        }
    }
}

void CrashBufFlushToSd(const char* pszBaseName) {
    __atomic_store_n(&g_bCrashCapturing, false, __ATOMIC_RELEASE);
    const size_t nCap = sizeof(g_CrashBuf) - 1;
    size_t nLen = __atomic_load_n(&g_nCrashBufLen, __ATOMIC_ACQUIRE);
    if (nLen == 0) {
        return;
    }
    if (nLen > nCap) {
        nLen = nCap;
    }
    const char* pszMount = WHBGetSdCardMountPath();
    if (!pszMount || !pszMount[0]) {
        return;
    }
    if (!pszBaseName || !pszBaseName[0]) {
        pszBaseName = "hl2u_crash";
    }
    char szPath[256], szPrev[256];
    snprintf(szPath, sizeof(szPath), "%s/" HL2U_SD_DIR "/%s.txt", pszMount, pszBaseName);
    snprintf(szPrev, sizeof(szPrev), "%s/" HL2U_SD_DIR "/%s_prev.txt", pszMount, pszBaseName);
    remove(szPrev);
    rename(szPath, szPrev);
    const int fd = open(szPath, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (fd >= 0) {
        size_t nWrittenTotal = 0;
        while (nWrittenTotal < nLen) {
            const ssize_t nWrote = write(fd, g_CrashBuf + nWrittenTotal, nLen - nWrittenTotal);
            if (nWrote <= 0) {
                if (nWrote < 0 && errno == EINTR) {
                    continue;
                }
                break;
            }
            nWrittenTotal += (size_t)nWrote;
        }
        fsync(fd);
        close(fd);
    }
}
volatile uint32_t g_bCrashing = 0;

bool TapLock() {
    if (!g_bTapEmergency) {
        OSFastMutex_Lock(&g_TapMutex);
        return true;
    }
    for (int i = 0; i < 200; ++i) {
        if (OSFastMutex_TryLock(&g_TapMutex)) {
            return true;
        }
        OSSleepTicks(OSMillisecondsToTicks(1));
    }
    return false;
}

void TapUnlock(bool bLocked) {
    if (bLocked) {
        OSFastMutex_Unlock(&g_TapMutex);
    }
}

void TapHandler(const char* pszMsg) {
    if (!pszMsg) {
        return;
    }
    // As SdLogHandler: '%' arrives doubled for the Cafe sink.
    char szLine[1024];
    size_t o = 0;
    for (const char* p = pszMsg; *p && o + 2 < sizeof(szLine); ++p) {
        szLine[o++] = *p;
        if (p[0] == '%' && p[1] == '%') {
            ++p;
        }
    }
    if (o == 0 || szLine[o - 1] != '\n') {
        szLine[o++] = '\n';
    }
    szLine[o] = '\0';

    const bool bLocked = TapLock();
    if (!bLocked && !g_bCrashing) {
        return;
    }
    char* pRecent = g_Recent[g_nRecent % kRecentLines];
    const size_t nRecent = o - 1 < (size_t)kRecentLen - 1 ? o - 1 : (size_t)kRecentLen - 1;
    memcpy(pRecent, szLine, nRecent);
    pRecent[nRecent] = '\0';
    ++g_nRecent;
    const size_t nRingPos = g_nStreamHead & (kStreamRing - 1);
    const size_t nFirst = (o <= kStreamRing - nRingPos) ? o : (kStreamRing - nRingPos);
    memcpy(g_Stream + nRingPos, szLine, nFirst);
    if (o > nFirst) {
        memcpy(g_Stream, szLine + nFirst, o - nFirst);
    }
    g_nStreamHead += (uint32_t)o;
    TapUnlock(bLocked);
    CrashBufAppend(szLine, o);
}

//------------------------------------------------------------------------------
// Remote command queue: server thread -> main thread.
//------------------------------------------------------------------------------
const int     kQueueLines = 64;
const int     kQueueLen = 256;
char          g_Queue[kQueueLines][kQueueLen];
unsigned      g_nQueueHead = 0, g_nQueueTail = 0;
OSFastMutex   g_QueueMutex;
void        (*g_pfnExecute)(const char*) = NULL;
volatile bool g_bRconEnabled = true;

// Lines starting with \x01 are the kit's own main-thread actions.
bool QueuePush(const char* pszLine) {
    OSFastMutex_Lock(&g_QueueMutex);
    const bool bRoom = g_nQueueHead - g_nQueueTail < (unsigned)kQueueLines;
    if (bRoom) {
        char* p = g_Queue[g_nQueueHead % kQueueLines];
        strncpy(p, pszLine, kQueueLen - 1);
        p[kQueueLen - 1] = '\0';
        ++g_nQueueHead;
    }
    OSFastMutex_Unlock(&g_QueueMutex);
    return bRoom;
}

bool QueuePop(char* pszOut) {
    OSFastMutex_Lock(&g_QueueMutex);
    const bool bAny = g_nQueueHead != g_nQueueTail;
    if (bAny) {
        memcpy(pszOut, g_Queue[g_nQueueTail % kQueueLines], kQueueLen);
        ++g_nQueueTail;
    }
    OSFastMutex_Unlock(&g_QueueMutex);
    return bAny;
}

//------------------------------------------------------------------------------
// Blobs (screenshots) for the clients.
//------------------------------------------------------------------------------
struct Blob_t {
    uint32_t m_nSeq;
    char     m_szName[64];
    uint8_t* m_pData;       // NULL: slot free
    uint32_t m_nSize;
    int      m_nRefs;       // clients still to send it
};
const int     kMaxBlobs = 4;
Blob_t        g_Blobs[kMaxBlobs];
uint32_t      g_nBlobSeqNext = 1;
OSFastMutex   g_BlobMutex;          // g_Blobs, g_nBlobSeqNext, the client count

//------------------------------------------------------------------------------
// The server.
//------------------------------------------------------------------------------
const uint16_t kPort = 4406;
const int      kMaxClients = 4;

struct Client_t {
    int       m_nFd;                // -1: slot free
    uint32_t  m_nAddr;              // host order
    uint32_t  m_nTextCursor;        // into g_Stream
    char      m_szIn[600];
    uint32_t  m_nIn;
    // !put
    FILE*     m_pPut;
    uint32_t  m_nPutLeft, m_nPutTotal;
    char      m_szPutPath[200];
    // blob being sent
    uint32_t  m_nBlobSeq;           // next blob seq this client is owed
    int       m_iBlob;              // slot being sent, -1 none
    uint32_t  m_nBlobSent;          // bytes of header+data sent
    char      m_szBlobHeader[100];
    uint32_t  m_nBlobHeader;
};
Client_t      g_Clients[kMaxClients];
volatile int  g_nClients = 0;
int           g_nListenFd = -1;

bool IsPrivate(uint32_t a) {
    return (a >> 24) == 10 || (a >> 24) == 127 || (a >> 20) == ((172u << 4) | 1u) ||
           (a >> 16) == ((192u << 8) | 168u) || (a >> 16) == ((169u << 8) | 254u);
}

void SetNonBlocking(int fd) {
    int nOne = 1;
    setsockopt(fd, SOL_SOCKET, SO_NONBLOCK, &nOne, sizeof(nOne));
}

void BlobRelease(int iBlob) {
    // g_BlobMutex held.
    Blob_t& b = g_Blobs[iBlob];
    if (--b.m_nRefs <= 0) {
        free(b.m_pData);
        b.m_pData = NULL;
        b.m_nRefs = 0;
    }
}

void CloseClient(Client_t& c, const char* pszWhy) {
    if (c.m_nFd < 0) {
        return;
    }
    close(c.m_nFd);
    c.m_nFd = -1;
    if (c.m_pPut) {
        fclose(c.m_pPut);
        c.m_pPut = NULL;
    }
    OSFastMutex_Lock(&g_BlobMutex);
    // Every blob from its next one on still counts this client.
    for (int i = 0; i < kMaxBlobs; ++i) {
        if (g_Blobs[i].m_pData && g_Blobs[i].m_nSeq >= c.m_nBlobSeq) {
            BlobRelease(i);
        }
    }
    --g_nClients;
    OSFastMutex_Unlock(&g_BlobMutex);
    HL2U_LogPrintf("HL2U: rcon: client %u.%u.%u.%u disconnected (%s)\n", c.m_nAddr >> 24,
                   (c.m_nAddr >> 16) & 255, (c.m_nAddr >> 8) & 255, c.m_nAddr & 255, pszWhy);
}

bool OpenListener() {
    const int fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (fd < 0) {
        return false;
    }
    int nOne = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &nOne, sizeof(nOne));
    sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(kPort);
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(fd, (sockaddr*)&addr, sizeof(addr)) < 0 || listen(fd, 2) < 0) {
        const int nErr = errno;
        close(fd);
        static int s_nReported = 0;
        if (s_nReported++ < 3) {
            HL2U_LogPrintf("HL2U: rcon: cannot listen on TCP %u (errno %d); retrying\n",
                           (unsigned)kPort, nErr);
        }
        return false;
    }
    SetNonBlocking(fd);
    g_nListenFd = fd;
    HL2U_LogPrintf("HL2U: rcon: listening on TCP %u (private LAN peers only)\n", (unsigned)kPort);
    return true;
}

// A path for !put / !launch: relative to the SD root, no "..", no
// backslashes, under one of the allowed prefixes.
bool PathAllowed(const char* pszPath, bool bLaunch) {
    if (!pszPath[0] || strstr(pszPath, "..") || strchr(pszPath, '\\') || strchr(pszPath, ':') ||
        pszPath[0] == '/') {
        return false;
    }
    if (strncmp(pszPath, HL2U_SD_DIR "/", sizeof(HL2U_SD_DIR "/") - 1) == 0 &&
        pszPath[sizeof(HL2U_SD_DIR "/") - 1]) {
        if (!bLaunch) {
            return true;
        }
        const size_t n = strlen(pszPath);
        return n > 5 && (strcmp(pszPath + n - 5, ".wuhb") == 0 || strcmp(pszPath + n - 4, ".rpx") == 0);
    }
    return bLaunch && strcmp(pszPath, "wiiu/apps/hl2u.wuhb") == 0;
}

void MakeParentDirs(const char* pszFull) {
    char sz[300];
    strncpy(sz, pszFull, sizeof(sz) - 1);
    sz[sizeof(sz) - 1] = '\0';
    // Skip the mount ("fs:/vol/external01/").
    char* pStart = strstr(sz, "external01/");
    for (char* p = pStart ? pStart + 11 : sz; *p; ++p) {
        if (*p == '/') {
            *p = '\0';
            mkdir(sz, 0777);
            *p = '/';
        }
    }
}

void StatusReport();

void HandleMeta(Client_t& c, char* pszLine) {
    char* pszArgs = pszLine + 1;
    while (*pszArgs && *pszArgs != ' ') {
        ++pszArgs;
    }
    if (*pszArgs) {
        *pszArgs++ = '\0';
    }
    const char* pszCmd = pszLine + 1;

    if (strcmp(pszCmd, "ping") == 0) {
        HL2U_LogPrintf("HL2U: rcon: pong\n");
    } else if (strcmp(pszCmd, "status") == 0) {
        StatusReport();
    } else if (strcmp(pszCmd, "shot") == 0) {
        char szName[64] = { 0 };
        unsigned nFlags = wiiu::kScreenshotStream | wiiu::kScreenshotSave;
        unsigned nWhich = 0;
        for (char* tok = strtok(pszArgs, " "); tok; tok = strtok(NULL, " ")) {
            if (strcmp(tok, "tv") == 0) {
                nWhich |= wiiu::kScreenshotTV;
            } else if (strcmp(tok, "drc") == 0) {
                nWhich |= wiiu::kScreenshotDRC;
            } else if (strcmp(tok, "both") == 0) {
                nWhich |= wiiu::kScreenshotTV | wiiu::kScreenshotDRC;
            } else if (strcmp(tok, "nosave") == 0) {
                nFlags &= ~(unsigned)wiiu::kScreenshotSave;
            } else {
                strncpy(szName, tok, sizeof(szName) - 1);
            }
        }
        nFlags |= nWhich ? nWhich : (unsigned)(wiiu::kScreenshotTV | wiiu::kScreenshotDRC);
        if (!wiiu::requestScreenshot(szName, nFlags)) {
            HL2U_LogPrintf("HL2U: rcon: !shot refused (one is already pending)\n");
        }
    } else if (strcmp(pszCmd, "put") == 0) {
        char* pszEnd = NULL;
        const unsigned long nBytes = strtoul(pszArgs, &pszEnd, 10);
        const char* pszPath = pszEnd;
        while (pszPath && *pszPath == ' ') {
            ++pszPath;
        }
        if (!pszEnd || pszEnd == pszArgs || !PathAllowed(pszPath, false) ||
            nBytes > 256u * 1024u * 1024u) {
            HL2U_LogPrintf("HL2U: rcon: put refused: '%s' (path must be under " HL2U_SD_DIR "/)\n", pszArgs);
            // The bytes still arrive; swallow them into nothing.
            c.m_pPut = NULL;
            c.m_nPutLeft = pszEnd && pszEnd != pszArgs ? (uint32_t)nBytes : 0;
            c.m_nPutTotal = c.m_nPutLeft;
            c.m_szPutPath[0] = '\0';
            return;
        }
        snprintf(c.m_szPutPath, sizeof(c.m_szPutPath), "%s/%s", WHBGetSdCardMountPath(), pszPath);
        char szPart[220];
        snprintf(szPart, sizeof(szPart), "%s.part", c.m_szPutPath);
        MakeParentDirs(szPart);
        c.m_pPut = fopen(szPart, "wb");
        c.m_nPutLeft = c.m_nPutTotal = (uint32_t)nBytes;
        HL2U_LogPrintf("HL2U: rcon: put %s (%lu bytes)%s\n", pszPath, nBytes,
                       c.m_pPut ? "" : " - cannot open it; discarding the bytes");
        if (!c.m_pPut) {
            c.m_szPutPath[0] = '\0';
        }
    } else if (strcmp(pszCmd, "launch") == 0) {
        if (!PathAllowed(pszArgs, true)) {
            HL2U_LogPrintf("HL2U: rcon: launch refused: '%s' (" HL2U_SD_DIR "/*.wuhb|*.rpx or "
                           "wiiu/apps/hl2u.wuhb)\n", pszArgs);
            return;
        }
        char sz[kQueueLen];
        snprintf(sz, sizeof(sz), "\x01launch %s", pszArgs);
        QueuePush(sz);
    } else if (strcmp(pszCmd, "quit") == 0) {
        QueuePush("\x01quit");
    } else {
        HL2U_LogPrintf("HL2U: rcon: unknown '!%s' (ping, status, shot, put, launch, quit)\n", pszCmd);
    }
}

void FinishPut(Client_t& c) {
    if (c.m_pPut) {
        fclose(c.m_pPut);
        c.m_pPut = NULL;
        char szPart[220];
        snprintf(szPart, sizeof(szPart), "%s.part", c.m_szPutPath);
        remove(c.m_szPutPath);
        const int r = rename(szPart, c.m_szPutPath);
        HL2U_LogPrintf("HL2U: rcon: put %s done (%u bytes)%s\n", c.m_szPutPath, c.m_nPutTotal,
                       r == 0 ? "" : " - RENAME FAILED, left as .part");
    }
}

// Read what the client sent. False: drop it.
bool ServiceInput(Client_t& c) {
    for (int nRounds = 0; nRounds < 64; ++nRounds) {
        if (c.m_nPutLeft > 0) {
            static uint8_t s_Buf[32 * 1024];
            const uint32_t nWant = c.m_nPutLeft < sizeof(s_Buf) ? c.m_nPutLeft : sizeof(s_Buf);
            const int r = recv(c.m_nFd, s_Buf, nWant, 0);
            if (r == 0) {
                return false;
            }
            if (r < 0) {
                return errno == EWOULDBLOCK || errno == EAGAIN;
            }
            if (c.m_pPut && fwrite(s_Buf, 1, r, c.m_pPut) != (size_t)r) {
                HL2U_LogPrintf("HL2U: rcon: put %s: write failed (card full?)\n", c.m_szPutPath);
                fclose(c.m_pPut);
                c.m_pPut = NULL;
            }
            c.m_nPutLeft -= (uint32_t)r;
            if (c.m_nPutLeft == 0) {
                FinishPut(c);
            }
            continue;
        }
        const int r = recv(c.m_nFd, c.m_szIn + c.m_nIn, 1, 0);
        if (r == 0) {
            return false;
        }
        if (r < 0) {
            return errno == EWOULDBLOCK || errno == EAGAIN;
        }
        // One byte at a time, so a !put's data never ends up in the line
        // buffer; lines are short and arrive rarely.
        const char ch = c.m_szIn[c.m_nIn];
        if (ch == '\n') {
            c.m_szIn[c.m_nIn] = '\0';
            if (c.m_nIn > 0 && c.m_szIn[c.m_nIn - 1] == '\r') {
                c.m_szIn[c.m_nIn - 1] = '\0';
            }
            c.m_nIn = 0;
            if (c.m_szIn[0] == '!') {
                HandleMeta(c, c.m_szIn);
            } else if (c.m_szIn[0]) {
                if (!QueuePush(c.m_szIn)) {
                    HL2U_LogPrintf("HL2U: rcon: queue full, dropped: %s\n", c.m_szIn);
                }
            }
        } else if (c.m_nIn + 1 < sizeof(c.m_szIn)) {
            ++c.m_nIn;
        }
    }
    return true;
}

// Send what the client is owed. False: drop it.
bool SendAll(int fd, const char* p, uint32_t n, uint32_t& nSent) {
    while (nSent < n) {
        const int r = send(fd, p + nSent, n - nSent, 0);
        if (r < 0) {
            return errno == EWOULDBLOCK || errno == EAGAIN;
        }
        nSent += (uint32_t)r;
    }
    return true;
}

bool ServiceOutput(Client_t& c, bool& bBusy) {
    // A blob in flight goes first: its header is only ever started at a line
    // boundary, and nothing else may be interleaved with its bytes.
    if (c.m_iBlob >= 0) {
        Blob_t& b = g_Blobs[c.m_iBlob];
        uint32_t nSent = c.m_nBlobSent;
        if (nSent < c.m_nBlobHeader) {
            if (!SendAll(c.m_nFd, c.m_szBlobHeader, c.m_nBlobHeader, nSent)) {
                return false;
            }
            c.m_nBlobSent = nSent;
            if (nSent < c.m_nBlobHeader) {
                bBusy = true;
                return true;
            }
        }
        uint32_t nData = nSent - c.m_nBlobHeader;
        const uint32_t nChunk = b.m_nSize - nData < 64 * 1024 ? b.m_nSize - nData : 64 * 1024;
        uint32_t nThis = 0;
        if (!SendAll(c.m_nFd, (const char*)b.m_pData + nData, nChunk, nThis)) {
            return false;
        }
        c.m_nBlobSent += nThis;
        bBusy = true;
        if (c.m_nBlobSent - c.m_nBlobHeader >= b.m_nSize) {
            OSFastMutex_Lock(&g_BlobMutex);
            c.m_nBlobSeq = b.m_nSeq + 1;
            BlobRelease(c.m_iBlob);
            OSFastMutex_Unlock(&g_BlobMutex);
            c.m_iBlob = -1;
        }
        return true;
    }

    // Text.
    static char s_Chunk[16 * 1024];
    uint32_t nAvail = 0;
    {
        const bool bLocked = TapLock();
        const uint32_t nHead = g_nStreamHead;
        if (nHead - c.m_nTextCursor > kStreamRing - sizeof(s_Chunk)) {
            // Fell behind (a blob was in flight, or a slow link): skip ahead.
            c.m_nTextCursor = nHead - kStreamRing / 2;
            while (g_Stream[(c.m_nTextCursor - 1) & (kStreamRing - 1)] != '\n' &&
                   c.m_nTextCursor != nHead) {
                ++c.m_nTextCursor;
            }
        }
        nAvail = nHead - c.m_nTextCursor;
        if (nAvail > sizeof(s_Chunk)) {
            nAvail = sizeof(s_Chunk);
        }
        for (uint32_t i = 0; i < nAvail; ++i) {
            s_Chunk[i] = g_Stream[(c.m_nTextCursor + i) & (kStreamRing - 1)];
        }
        TapUnlock(bLocked);
    }
    if (nAvail > 0) {
        uint32_t nSent = 0;
        if (!SendAll(c.m_nFd, s_Chunk, nAvail, nSent)) {
            return false;
        }
        c.m_nTextCursor += nSent;
        bBusy = true;
        if (nSent < nAvail) {
            return true;
        }
    }
    // At a line boundary (everything up to the head sent; the tap only ever
    // writes whole lines): start the next blob owed, if any.
    if (c.m_nTextCursor == g_nStreamHead) {
        OSFastMutex_Lock(&g_BlobMutex);
        int iBest = -1;
        for (int i = 0; i < kMaxBlobs; ++i) {
            if (g_Blobs[i].m_pData && g_Blobs[i].m_nSeq >= c.m_nBlobSeq &&
                (iBest < 0 || g_Blobs[i].m_nSeq < g_Blobs[iBest].m_nSeq)) {
                iBest = i;
            }
        }
        if (iBest >= 0) {
            c.m_iBlob = iBest;
            c.m_nBlobSent = 0;
            c.m_nBlobHeader = (uint32_t)snprintf(c.m_szBlobHeader, sizeof(c.m_szBlobHeader),
                                                 "\x01HL2U-BLOB %u %s\n",
                                                 (unsigned)g_Blobs[iBest].m_nSize,
                                                 g_Blobs[iBest].m_szName);
            bBusy = true;
        }
        OSFastMutex_Unlock(&g_BlobMutex);
    }
    return true;
}

void CloseAll(const char* pszWhy) {
    for (int i = 0; i < kMaxClients; ++i) {
        CloseClient(g_Clients[i], pszWhy);
    }
    if (g_nListenFd >= 0) {
        close(g_nListenFd);
        g_nListenFd = -1;
        HL2U_LogPrintf("HL2U: rcon: listener closed (%s)\n", pszWhy);
    }
}

void AcceptClients() {
    for (;;) {
        sockaddr_in addr;
        socklen_t nLen = sizeof(addr);
        const int fd = accept(g_nListenFd, (sockaddr*)&addr, &nLen);
        if (fd < 0) {
            return;
        }
        const uint32_t a = ntohl(addr.sin_addr.s_addr);
        if (!IsPrivate(a)) {
            close(fd);
            HL2U_LogPrintf("HL2U: rcon: refused %u.%u.%u.%u (not a private LAN address)\n",
                           a >> 24, (a >> 16) & 255, (a >> 8) & 255, a & 255);
            continue;
        }
        int iFree = -1;
        for (int i = 0; i < kMaxClients; ++i) {
            if (g_Clients[i].m_nFd < 0) {
                iFree = i;
                break;
            }
        }
        if (iFree < 0) {
            close(fd);
            HL2U_LogPrintf("HL2U: rcon: refused %u.%u.%u.%u (%d clients already)\n", a >> 24,
                           (a >> 16) & 255, (a >> 8) & 255, a & 255, kMaxClients);
            continue;
        }
        SetNonBlocking(fd);
        int nOne = 1;
        setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &nOne, sizeof(nOne));
        Client_t& c = g_Clients[iFree];
        memset(&c, 0, sizeof(c));
        c.m_nAddr = a;
        c.m_iBlob = -1;
        c.m_nTextCursor = g_nStreamHead;
        OSFastMutex_Lock(&g_BlobMutex);
        c.m_nBlobSeq = g_nBlobSeqNext;
        c.m_nFd = fd;
        ++g_nClients;
        OSFastMutex_Unlock(&g_BlobMutex);
        HL2U_LogPrintf("HL2U: rcon: client %u.%u.%u.%u connected (%d of %d)\n", a >> 24,
                       (a >> 16) & 255, (a >> 8) & 255, a & 255, (int)g_nClients, kMaxClients);
    }
}

// HL2U: what the exception callback saw (2026-12-28). The Portal soaks froze in 6 of
// 6 runs with the crash handler on and it never logged a line, so each entry
// is noted here first: plain stores, no log, no lock. Another core prints it
// (PrintExceptions), so a core that dies inside the handler still shows how
// far it came.
struct ExcNote_t {
    volatile uint32_t m_nStage;     // see ExcStageName
    uint32_t m_nType, m_nCore, m_nTime;
    uint32_t m_nSrr0, m_nSrr1, m_nDar, m_nDsisr, m_nLr, m_nSp;
    OSThread* m_pThread;
};
const uint32_t     kExcNotes = 8;
ExcNote_t          g_ExcNotes[kExcNotes];   // the first ones; later ones only count
volatile uint32_t  g_nExcCount = 0;
ExcNote_t* volatile g_pExcTaken = NULL;     // the one CrashEntry reports
volatile uint32_t  g_nWatchTicks = 0;       // WatchdogThread's loop count
volatile bool      g_bWatchdogUp = false;
void PrintExceptions(const char* pszFrom, bool bAlways);
void WatchTheWatchdog();

int RconThread(int, const char**) {
    uint32_t nLastListenTry = 0;
    for (;;) {
        if (!g_bRconEnabled) {
            if (g_nListenFd >= 0) {
                CloseAll("hl2u_rcon 0");
            }
            PrintExceptions("rcon thread", false);
            WatchTheWatchdog();
            OSSleepTicks(OSMillisecondsToTicks(200));
            continue;
        }
        if (g_nListenFd < 0) {
            if (NowMs() - nLastListenTry < 2000 && nLastListenTry != 0) {
                OSSleepTicks(OSMillisecondsToTicks(100));
                continue;
            }
            nLastListenTry = NowMs();
            if (!OpenListener()) {
                continue;
            }
        }
        AcceptClients();
        bool bBusy = false;
        for (int i = 0; i < kMaxClients; ++i) {
            Client_t& c = g_Clients[i];
            if (c.m_nFd < 0) {
                continue;
            }
            if (!ServiceInput(c)) {
                CloseClient(c, "closed by peer");
                continue;
            }
            if (!ServiceOutput(c, bBusy)) {
                CloseClient(c, "send failed");
            }
        }
        OSSleepTicks(OSMillisecondsToTicks(bBusy ? 1 : 15));
    }
    return 0;
}

//------------------------------------------------------------------------------
// Watchdog and crash handler.
//------------------------------------------------------------------------------
OSThread*        g_pMain = NULL;
OSThread* volatile g_pRender = NULL;    // the MatQueue thread (mat_queue_mode 2), or NULL
volatile uint32_t g_nBeatMs = 0;        // NowMs() of the last heartbeat; 0 = never
volatile uint32_t g_nBeats = 0;
volatile uint32_t g_nFrames = 0;        // onFrameComplete calls (screenshot_wiiu.cpp)
volatile uint32_t g_nLastFrameMs = 0;
volatile bool     g_bPaused = false;
volatile int      g_nHangMs = 10000;
volatile int      g_nExitMs = 30000;
volatile bool     g_bEmergencyExitStarted = false;

const int kMaxFrames = 32;

struct Snapshot_t {
    OSContext m_Context;
    uint32_t  m_nStackLo, m_nStackHi;
    uint32_t  m_Chain[kMaxFrames];      // saved LRs
    uint32_t  m_ChainSp[kMaxFrames];
    int       m_nChain;
    bool      m_bStale;                 // the thread was still running when read
};

bool StackWordOk(uint32_t a, uint32_t lo, uint32_t hi) {
    return (a & 3) == 0 && a >= lo && a + 8 <= hi;
}

void WalkChain(Snapshot_t& s) {
    s.m_nChain = 0;
    uint32_t sp = s.m_Context.gpr[1];
    for (int i = 0; i < kMaxFrames; ++i) {
        if (!StackWordOk(sp, s.m_nStackLo, s.m_nStackHi)) {
            break;
        }
        const uint32_t back = *(const volatile uint32_t*)sp;
        if (back <= sp || !StackWordOk(back, s.m_nStackLo, s.m_nStackHi)) {
            break;
        }
        s.m_ChainSp[s.m_nChain] = back;
        s.m_Chain[s.m_nChain++] = *(const volatile uint32_t*)(back + 4);
        sp = back;
    }
}

// The thread's stack as OSThread records it - unless sp is not in it (the
// main thread runs on a stack the loader set up, which Cemu at least does not
// record there): then a 4 MiB window above sp, inside MEM2.
void StackBounds(OSThread* t, uint32_t sp, uint32_t& lo, uint32_t& hi) {
    const uint32_t a = t ? (uint32_t)(uintptr_t)t->stackStart : 0;
    const uint32_t b = t ? (uint32_t)(uintptr_t)t->stackEnd : 0;
    lo = a < b ? a : b;
    hi = a < b ? b : a;
    if (sp < lo || sp >= hi) {
        lo = sp;
        hi = sp + 4u * 1024u * 1024u;
        if (sp < 0x10000000u || hi > 0x50000000u) {
            hi = lo;   // not a plausible stack at all: no back chain
        }
    }
}

void LogSymbol(const char* pszTag, const char* pszWhat, uint32_t addr) {
    char szSym[160];
    szSym[0] = '\0';
    if (addr >= 0x01000000u && addr < 0x10000000u) {
        OSGetSymbolName(addr, szSym, sizeof(szSym));
    }
    HL2U_LogPrintf("HL2U: %s:   %s 0x%08x %s\n", pszTag, pszWhat, (unsigned)addr, szSym);
}

void LogReport(const char* pszTag, OSThread* pThread, const Snapshot_t& s, bool bCrash) {
    const OSContext& c = s.m_Context;
    HL2U_LogPrintf("HL2U: %s: thread %p '%s' %s\n", pszTag, (void*)pThread,
                   pThread && pThread->name ? pThread->name : "?",
                   s.m_bStale ? "(still running when read: registers may be stale)" : "");
    HL2U_LogPrintf("HL2U: %s:   pc=0x%08x lr=0x%08x ctr=0x%08x cr=0x%08x msr=0x%08x xer=0x%08x\n",
                   pszTag, (unsigned)c.srr0, (unsigned)c.lr, (unsigned)c.ctr, (unsigned)c.cr,
                   (unsigned)c.srr1, (unsigned)c.xer);
    if (bCrash) {
        HL2U_LogPrintf("HL2U: %s:   dar=0x%08x dsisr=0x%08x\n", pszTag, (unsigned)c.dar,
                       (unsigned)c.dsisr);
    }
    for (int i = 0; i < 32; i += 8) {
        HL2U_LogPrintf("HL2U: %s:   r%-2d %08x %08x %08x %08x %08x %08x %08x %08x\n", pszTag, i,
                       (unsigned)c.gpr[i], (unsigned)c.gpr[i + 1], (unsigned)c.gpr[i + 2],
                       (unsigned)c.gpr[i + 3], (unsigned)c.gpr[i + 4], (unsigned)c.gpr[i + 5],
                       (unsigned)c.gpr[i + 6], (unsigned)c.gpr[i + 7]);
    }
    HL2U_LogPrintf("HL2U: %s: backtrace (stack %08x-%08x, sp %08x):\n", pszTag,
                   (unsigned)s.m_nStackLo, (unsigned)s.m_nStackHi, (unsigned)c.gpr[1]);
    LogSymbol(pszTag, "#pc", c.srr0);
    LogSymbol(pszTag, "#lr", c.lr);
    for (int i = 0; i < s.m_nChain; ++i) {
        char szWhat[16];
        snprintf(szWhat, sizeof(szWhat), "#%d", i);
        LogSymbol(pszTag, szWhat, s.m_Chain[i]);
    }
    HL2U_LogPrintf("HL2U: dbg: anchor HL2U_LogPrintf=0x%08x\n",
                   (unsigned)(uintptr_t)&HL2U_LogPrintf);
}

// GPU: is it still retiring work?
bool LogGpuStatus(const char* pszTag) {
    const OSTime nSubmitted = GX2GetLastSubmittedTimeStamp();
    const OSTime nRetired0 = GX2GetRetiredTimeStamp();
    OSSleepTicks(OSMillisecondsToTicks(300));
    const OSTime nRetired = GX2GetRetiredTimeStamp();
    const bool bHung = nRetired < nSubmitted && nRetired == nRetired0;
    HL2U_LogPrintf("HL2U: %s: gpu: last submitted %llu, retired %llu (%lld ticks behind, %s)\n",
                   pszTag, (unsigned long long)nSubmitted, (unsigned long long)nRetired,
                   (long long)(nSubmitted - nRetired),
                   nRetired >= nSubmitted ? "idle" : bHung ? "NOT RETIRING: GPU hung" : "busy, moving");
    return bHung;
}

//------------------------------------------------------------------------------
// HL2U: the raw hang dump (2026-12-12). Four hardware hangs printed the HANG
// line and nothing more: the report's next log line went to the SD sink, which
// in emergency mode wrote without its mutex and so blocked on newlib's FILE
// lock (or on the card) held by the hung thread. This dump goes out first,
// over a UDP socket of its own (opened at start), formatted on the stack:
// no log sink, no mutex, no malloc, no file. Every thread of the process
// (OSThread::activeLink) with its state, what it waits on and who owns that,
// and its back chain; then the breadcrumb ring (HL2U_Crumb). Lines start with
// "HL2U: hd:"; tools/hw_symbolize.py resolves the addresses.
//------------------------------------------------------------------------------
struct Crumb_t {
    uint32_t  m_nTime;      // OSGetTime, low word
    OSThread* m_pThread;
    uint32_t  m_nId;
    uint32_t  m_nArg;
};
const uint32_t    kCrumbs = 1024;   // power of two
Crumb_t           g_Crumbs[kCrumbs];
volatile uint32_t g_nCrumbHead = 0;

int         g_nDumpSock = -1;
sockaddr_in g_DumpAddr;

void DumpOpen() {
    if (g_nDumpSock >= 0) {
        return;
    }
    const int s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s < 0) {
        return;
    }
    int nOne = 1;
    setsockopt(s, SOL_SOCKET, SO_BROADCAST, &nOne, sizeof(nOne));
    memset(&g_DumpAddr, 0, sizeof(g_DumpAddr));
    g_DumpAddr.sin_family = AF_INET;
    g_DumpAddr.sin_port = htons(4405);
    g_DumpAddr.sin_addr.s_addr = htonl(INADDR_BROADCAST);
    g_nDumpSock = s;
}

void DumpLine(const char* pszFormat, ...) __attribute__((format(printf, 1, 2)));
void DumpLine(const char* pszFormat, ...) {
    char sz[480];
    va_list args;
    va_start(args, pszFormat);
    int n = vsnprintf(sz, sizeof(sz) - 2, pszFormat, args);
    va_end(args);
    if (n < 0) {
        return;
    }
    if (n > (int)sizeof(sz) - 3) {
        n = (int)sizeof(sz) - 3;
    }
    sz[n++] = '\n';
    sz[n] = '\0';
    if (g_nDumpSock >= 0) {
        sendto(g_nDumpSock, sz, n, 0, (sockaddr*)&g_DumpAddr, sizeof(g_DumpAddr));
    }
    CrashBufAppend(sz, (size_t)n);
}

// The app's data and heaps (0x10000000-0x50000000) and the Aroma modules'
// memory (0x80000000-0x90000000: their threads - FTP, Wiiload - are in the
// process's active thread list too).
bool PtrOk(const void* p, uint32_t nBytes) {
    const uint32_t a = (uint32_t)(uintptr_t)p;
    if (a + nBytes <= a) {
        return false;
    }
    return (a >= 0x10000000u && a + nBytes <= 0x50000000u) ||
           (a >= 0x80000000u && a + nBytes <= 0x90000000u);
}

// A C string at p, copied safely (printable ASCII only, at most n-1 chars).
void SafeStr(const char* p, char* pszOut, int n) {
    int o = 0;
    if (p && PtrOk(p, 1)) {
        for (; o < n - 1 && PtrOk(p + o, 1); ++o) {
            const char ch = p[o];
            if (ch == '\0') {
                break;
            }
            pszOut[o] = (ch >= ' ' && ch < 127) ? ch : '?';
        }
    }
    pszOut[o] = '\0';
}

// The name of what a thread queue belongs to: mutex, event, message queue,
// condition, semaphore... (tag + name at +4 for all of them).
void DescribeObject(const void* pObj, char* pszOut, int n) {
    if (!pObj || !PtrOk(pObj, 8)) {
        snprintf(pszOut, n, "%p", pObj);
        return;
    }
    const uint32_t nTag = *(const volatile uint32_t*)pObj;
    char szTag[5];
    for (int i = 0; i < 4; ++i) {
        const char ch = (char)(nTag >> (24 - 8 * i));
        szTag[i] = (ch >= ' ' && ch < 127) ? ch : '.';
    }
    szTag[4] = '\0';
    char szName[40];
    SafeStr(*(const char* const volatile*)((const uint8_t*)pObj + 4), szName, sizeof(szName));
    snprintf(pszOut, n, "%p[%s '%s']", pObj, szTag, szName);
}

void DumpThread(OSThread* t, int nMaxChain) {
    char szName[40];
    SafeStr(t->name, szName, sizeof(szName));
    const OSContext& c = t->context;
    char szQueue[96] = "-";
    if (t->queue && PtrOk(t->queue, sizeof(OSThreadQueue))) {
        DescribeObject(t->queue->parent, szQueue, sizeof(szQueue));
    } else if (t->queue) {
        snprintf(szQueue, sizeof(szQueue), "q%p", (void*)t->queue);
    }
    char szMutex[96] = "-";
    if (t->mutex && PtrOk(t->mutex, sizeof(OSMutex))) {
        char szOwner[40];
        OSThread* pOwner = t->mutex->owner;
        SafeStr(pOwner && PtrOk(pOwner, sizeof(OSThread)) ? pOwner->name : NULL, szOwner,
                sizeof(szOwner));
        char szObj[64];
        DescribeObject(t->mutex, szObj, sizeof(szObj));
        snprintf(szMutex, sizeof(szMutex), "%s owner %p '%s'", szObj, (void*)pOwner, szOwner);
    }
    char szFast[96] = "-";
    if (t->fastMutex && PtrOk(t->fastMutex, sizeof(OSFastMutex))) {
        char szObj[64];
        DescribeObject(t->fastMutex, szObj, sizeof(szObj));
        const uint32_t* w = (const uint32_t*)t->fastMutex;
        // Words 7-8 (after tag, name, unk, queue, link) hold the lock word
        // (owner thread | flags) and the count.
        snprintf(szFast, sizeof(szFast), "%s lock %08x %08x", szObj, (unsigned)w[7],
                 (unsigned)w[8]);
    }
    DumpLine("HL2U: hd: T %p id %u '%s' st %u pri %d/%d sus %d aff %x req %u | pc %08x lr %08x "
             "sp %08x | wait %s | mutex %s | fmutex %s | wakes %u cpu %u us",
             (void*)t, (unsigned)t->id, szName, (unsigned)t->state, (int)t->priority,
             (int)t->basePriority, (int)t->suspendCounter, (unsigned)(t->attr & 7),
             (unsigned)t->requestFlag, (unsigned)c.srr0, (unsigned)c.lr, (unsigned)c.gpr[1],
             szQueue, szMutex, szFast, (unsigned)t->wakeCount,
             (unsigned)(t->coreTimeConsumedNs / 1000u));
    // Back chain from the saved sp.
    uint32_t lo, hi;
    StackBounds(t, c.gpr[1], lo, hi);
    char szChain[400];
    int o = snprintf(szChain, sizeof(szChain), "HL2U: hd:   chain");
    uint32_t sp = c.gpr[1];
    for (int i = 0; i < nMaxChain && o < (int)sizeof(szChain) - 12; ++i) {
        if (!StackWordOk(sp, lo, hi)) {
            break;
        }
        const uint32_t back = *(const volatile uint32_t*)sp;
        if (back <= sp || !StackWordOk(back, lo, hi)) {
            break;
        }
        o += snprintf(szChain + o, sizeof(szChain) - o, " %08x",
                      (unsigned)*(const volatile uint32_t*)(back + 4));
        sp = back;
        if (o > 300) {
            DumpLine("%s", szChain);
            o = snprintf(szChain, sizeof(szChain), "HL2U: hd:   chain+");
        }
    }
    DumpLine("%s", szChain);
}

void DumpOneCrumb(const char* pszWhat, uint32_t i, uint32_t nNow) {
    const Crumb_t& k = g_Crumbs[i & (kCrumbs - 1)];
    char szId[5];
    for (int j = 0; j < 4; ++j) {
        const char ch = (char)(k.m_nId >> (24 - 8 * j));
        szId[j] = (ch >= ' ' && ch < 127) ? ch : '.';
    }
    szId[4] = '\0';
    char szName[32];
    SafeStr(k.m_pThread && PtrOk(k.m_pThread, sizeof(OSThread)) ? k.m_pThread->name : NULL,
            szName, sizeof(szName));
    DumpLine("HL2U: hd:  %s %u: -%u us %p '%s' %s %u", pszWhat, (unsigned)i,
             (unsigned)OSTicksToMicroseconds(nNow - k.m_nTime), (void*)k.m_pThread, szName, szId,
             (unsigned)k.m_nArg);
}

void DumpCrumbs(int nMax) {
    // The last crumb of each thread first (the ring fills with the busy
    // ones), then the last nMax in order.
    {
        const uint32_t nHead = g_nCrumbHead;
        const uint32_t nNow = (uint32_t)OSGetTime();
        const uint32_t nAll = nHead < kCrumbs ? nHead : kCrumbs;
        OSThread* aSeen[32];
        int nSeen = 0;
        for (uint32_t n = 0; n < nAll && nSeen < 32; ++n) {
            const uint32_t i = nHead - 1 - n;
            OSThread* t = g_Crumbs[i & (kCrumbs - 1)].m_pThread;
            bool bSeen = false;
            for (int j = 0; j < nSeen; ++j) {
                bSeen = bSeen || aSeen[j] == t;
            }
            if (!bSeen) {
                aSeen[nSeen++] = t;
                DumpOneCrumb("last", i, nNow);
            }
        }
    }
    const uint32_t nHead = g_nCrumbHead;
    const uint32_t nCount = nHead < (uint32_t)nMax ? nHead : (uint32_t)nMax;
    const uint32_t nNow = (uint32_t)OSGetTime();
    DumpLine("HL2U: hd: crumbs: last %u of %u (age in us, thread, id, arg)", (unsigned)nCount,
             (unsigned)nHead);
    for (uint32_t i = nHead - nCount; i != nHead; ++i) {
        DumpOneCrumb("crumb", i, nNow);
    }
}

extern "C" {
extern const char* volatile g_pszHL2ULastGX2;     // gx2_coreguard_wiiu.cpp
extern volatile uint32_t g_nHL2ULastGX2Caller;
extern OSThread* volatile g_pHL2ULastGX2Thread;
extern volatile uint32_t g_nHL2ULastGX2Time;
}

const char* ExcStageName(uint32_t n) {
    static const char* const s_Names[] = {
        "none", "entered the callback", "context saved", "leaving the callback for CrashEntry",
        "refused (a second one), leaving to the OS", "CrashEntry running", "first log line out",
        "report done", "written to the card",
    };
    return n < sizeof(s_Names) / sizeof(s_Names[0]) ? s_Names[n] : "?";
}

// Prints when the count or a stage changed since the caller's core last
// printed, or always. Run by threads on cores 0 and 2.
void PrintExceptions(const char* pszFrom, bool bAlways) {
    static uint32_t s_nSeen[3];
    const uint32_t nCount = g_nExcCount;
    const uint32_t nNotes = nCount < kExcNotes ? nCount : kExcNotes;
    uint32_t nKey = nCount;
    for (uint32_t i = 0; i < nNotes; ++i) {
        nKey = nKey * 31u + g_ExcNotes[i].m_nStage;
    }
    uint32_t& nSeen = s_nSeen[OSGetCoreId() % 3];
    if (!bAlways && nKey == nSeen) {
        return;
    }
    nSeen = nKey;
    DumpOpen();
    DumpLine("HL2U: hd: exc: handler entered %u times (seen by %s, core %u)", (unsigned)nCount,
             pszFrom, (unsigned)OSGetCoreId());
    for (uint32_t i = 0; i < nNotes; ++i) {
        const ExcNote_t& e = g_ExcNotes[i];
        DumpLine("HL2U: hd: exc %u: type %u core %u thread %p, %u us ago | srr0 %08x srr1 %08x "
                 "dar %08x dsisr %08x lr %08x sp %08x | stage %u: %s", (unsigned)i,
                 (unsigned)e.m_nType, (unsigned)e.m_nCore, (void*)e.m_pThread,
                 (unsigned)OSTicksToMicroseconds((uint32_t)OSGetTime() - e.m_nTime),
                 (unsigned)e.m_nSrr0, (unsigned)e.m_nSrr1, (unsigned)e.m_nDar,
                 (unsigned)e.m_nDsisr, (unsigned)e.m_nLr, (unsigned)e.m_nSp,
                 (unsigned)e.m_nStage, ExcStageName(e.m_nStage));
    }
}

void HangDump(uint32_t nAgeMs, int nRound) {
    DumpOpen();
    if (nRound == 0) {
        CrashBufBegin();
    }
    OSThread* m = g_pMain;
    DumpLine("HL2U: hd: BEGIN round %d: no heartbeat for %u ms; main thread %p; anchor "
             "HL2U_LogPrintf=0x%08x; gpu submitted %llu retired %llu; core %u",
             nRound, (unsigned)nAgeMs, (void*)m, (unsigned)(uintptr_t)&HL2U_LogPrintf,
             (unsigned long long)GX2GetLastSubmittedTimeStamp(),
             (unsigned long long)GX2GetRetiredTimeStamp(), (unsigned)OSGetCoreId());
    {
        uint32_t nCalls, nOffCore, nMaxUs;
        bool bBusy;
        if (wiiu::fsCore0Stats(&nCalls, &nOffCore, &nMaxUs, &bBusy)) {
            DumpLine("HL2U: hd: fscore0: %u calls, %u off core 0, longest %u us, %s",
                     (unsigned)nCalls, (unsigned)nOffCore, (unsigned)nMaxUs,
                     bBusy ? "in a call" : "idle");
        }
    }
    {
        char szGx2[40], szThr[32];
        SafeStr(g_pszHL2ULastGX2, szGx2, sizeof(szGx2));
        OSThread* pGt = g_pHL2ULastGX2Thread;
        SafeStr(pGt && PtrOk(pGt, sizeof(OSThread)) ? pGt->name : NULL, szThr, sizeof(szThr));
        DumpLine("HL2U: hd: last GX2 call %s from %08x by %p '%s', %u us ago", szGx2,
                 (unsigned)g_nHL2ULastGX2Caller, (void*)pGt, szThr,
                 (unsigned)OSTicksToMicroseconds((uint32_t)OSGetTime() - g_nHL2ULastGX2Time));
    }
    {
        for (int i = 0; i < 3; ++i) {
            const HL2UIrqView_t& q = *(const HL2UIrqView_t*)HL2U_IrqSlot(i);
            char szT[32];
            SafeStr(q.c && PtrOk(q.c, sizeof(OSThread)) ? q.c->name : NULL, szT, sizeof(szT));
            DumpLine("HL2U: hd: irq-off core %d: depth %u, last %s %p by %p '%s' from %08x, %s, "
                     "%u us ago", i, (unsigned)q.a, q.b ? "spinlock" : "OSDisableInterrupts", q.b,
                     (void*)q.c, szT, (unsigned)q.d,
                     q.f == 0 ? "SPINNING in Acquire" :
                     q.f == 1 ? "held" :
                     q.f == 2 ? "RELEASING" : "released",
                     (unsigned)OSTicksToMicroseconds((uint32_t)OSGetTime() - q.e));
        }
    }
    if (m) {
        DumpLine("HL2U: hd: main:");
        DumpThread(m, 40);
        const OSContext& c = m->context;
        for (int i = 0; i < 32; i += 8) {
            DumpLine("HL2U: hd:   r%-2d %08x %08x %08x %08x %08x %08x %08x %08x", i,
                     (unsigned)c.gpr[i], (unsigned)c.gpr[i + 1], (unsigned)c.gpr[i + 2],
                     (unsigned)c.gpr[i + 3], (unsigned)c.gpr[i + 4], (unsigned)c.gpr[i + 5],
                     (unsigned)c.gpr[i + 6], (unsigned)c.gpr[i + 7]);
        }
        DumpLine("HL2U: hd:   ctr %08x cr %08x", (unsigned)c.ctr, (unsigned)c.cr);
    }
    PrintExceptions("hang dump", true);
    DumpCrumbs(nRound == 0 ? 96 : 24);
    // Every thread: back to the head of the active list, then forward.
    OSThread* t = m ? m : OSGetCurrentThread();
    for (int i = 0; i < 256 && t->activeLink.prev && PtrOk(t->activeLink.prev, sizeof(OSThread)) &&
                    t->activeLink.prev->tag == OS_THREAD_TAG;
         ++i) {
        t = t->activeLink.prev;
    }
    int nThreads = 0;
    for (; t && nThreads < 96; t = t->activeLink.next) {
        if (!PtrOk(t, sizeof(OSThread)) || t->tag != OS_THREAD_TAG) {
            DumpLine("HL2U: hd: (thread list ends at %p)", (void*)t);
            break;
        }
        if (t != m) {
            DumpThread(t, 16);
        }
        ++nThreads;
    }
    DumpLine("HL2U: hd: END round %d (%d threads)", nRound, nThreads);
}

// The last lines, copied before the report logs anything of its own.
char     g_RecentCopy[kRecentLines][kRecentLen];
unsigned g_nRecentCopy = 0;

void SnapRecent() {
    const bool bLocked = TapLock();
    const unsigned nEnd = g_nRecent;
    const unsigned nCount = nEnd < (unsigned)kRecentLines ? nEnd : (unsigned)kRecentLines;
    for (unsigned i = 0; i < nCount; ++i) {
        memcpy(g_RecentCopy[i], g_Recent[(nEnd - nCount + i) % kRecentLines], kRecentLen);
    }
    g_nRecentCopy = nCount;
    TapUnlock(bLocked);
}

void LogRecent(const char* pszTag) {
    HL2U_LogPrintf("HL2U: %s: last %u log lines before this report:\n", pszTag, g_nRecentCopy);
    for (unsigned i = 0; i < g_nRecentCopy; ++i) {
        HL2U_LogPrintf("HL2U: %s:  | %s\n", pszTag, g_RecentCopy[i]);
    }
}

// HL2U: the core a thread is pinned to (its affinity has one core bit), or
// nDefault. The main thread is pinned to core 1 at start (tier0
// InitMainThread) and moves with hl2u_qms_main_core (moveCurrentThreadToCore,
// which pins it to the new core alone); the MatQueue thread is pinned to 1.
const uint32_t kMainCore = 1;   // ProcUI's and GX2's core
uint32_t PinnedCore(OSThread* t, uint32_t nDefault) {
    if (!t) {
        return nDefault;
    }
    switch (OSGetThreadAffinity(t) & OS_THREAD_ATTRIB_AFFINITY_ANY) {
    case OS_THREAD_ATTRIB_AFFINITY_CPU0: return 0;
    case OS_THREAD_ATTRIB_AFFINITY_CPU1: return 1;
    case OS_THREAD_ATTRIB_AFFINITY_CPU2: return 2;
    default: return nDefault;
    }
}

const uint32_t s_aCoreAffinity[3] = {
    OS_THREAD_ATTRIB_AFFINITY_CPU0, OS_THREAD_ATTRIB_AFFINITY_CPU1, OS_THREAD_ATTRIB_AFFINITY_CPU2 };

// The exit thread: on the main thread's core, at the top priority, so it runs
// whatever the hung main thread is doing there - a suspend only takes effect
// at once on a thread of the same core (see the snapshot comment below). Then
// it moves to core 1, ProcUI's and the MatQueue thread's, and suspends that
// one the same way. With the main thread on core 1 (mode 0, or the old
// queued layout) both happen on core 1, as before.
OSThread  g_ExitThread __attribute__((aligned(16)));
uint8_t   g_ExitStack[64 * 1024] __attribute__((aligned(16)));
char      g_szExitWhy[96];
int       g_bExitGpuHung = 0;

int ExitThread(int, const char**) {
    if (g_pMain && g_pMain != OSGetCurrentThread()) {
        OSSuspendThread(g_pMain);
    }
    // HL2U: core2main - this thread is on core 2 with the engine thread; the
    // exit's GX2/ProcUI half runs on the servant (core 1), which suspends the
    // MatQueue thread there first (platform_wiiu.cpp RunExitTailOnServant).
    // A created thread cannot move to core 1 on the console anyway.
    if (wiiu::servantActive()) {
        HL2U_EmergencyExit(g_szExitWhy, g_bExitGpuHung);
    }
    if (OSGetCoreId() != kMainCore) {
        wiiu::moveCurrentThreadToCore(kMainCore);
    }
    // The MatQueue thread runs on core 1 and may be mid-frame in GX2.
    OSThread* pRender = g_pRender;
    if (pRender && pRender != OSGetCurrentThread()) {
        OSSuspendThread(pRender);
    }
    HL2U_EmergencyExit(g_szExitWhy, g_bExitGpuHung);
    return 0;
}

void StartEmergencyExit(const char* pszWhy, bool bGpuHung) {
    if (g_bEmergencyExitStarted) {
        return;
    }
    g_bEmergencyExitStarted = true;
    strncpy(g_szExitWhy, pszWhy, sizeof(g_szExitWhy) - 1);
    g_bExitGpuHung = bGpuHung ? 1 : 0;
    const uint32_t nMainCore = PinnedCore(g_pMain, kMainCore);
    HL2U_LogPrintf("HL2U: watchdog: leaving to the Wii U menu from an exit thread on core %u "
                   "(%s)%s\n", (unsigned)nMainCore,
                   pszWhy, bGpuHung ? "; the GPU is hung, so the OS may not be able to take the "
                                      "foreground back" : "");
    HL2U_LogFlush();
    if (!OSCreateThread(&g_ExitThread, ExitThread, 0, NULL, g_ExitStack + sizeof(g_ExitStack),
                        sizeof(g_ExitStack), 0, s_aCoreAffinity[nMainCore])) {
        HL2U_LogPrintf("HL2U: watchdog: could not create the exit thread\n");
        HL2U_LogFlush();
        return;
    }
    OSSetThreadName(&g_ExitThread, "hl2u_exit");
    OSResumeThread(&g_ExitThread);
}

// The main thread's (and the MatQueue thread's) registers and back chain for
// a hang report, read on core 1 - their core - by a thread at priority 0.
//
// HL2U: not OSSuspendThread from this thread. On a thread that is RUNNING on
// another core, OSSuspendThread does not stop it: it posts a suspend request
// and sleeps until the target acts on it, which the target does only at one
// of the OS's cancel/suspend points with no OSMutex held. On the console that
// did not happen for whole sessions: every hardware HANG report stopped after
// its first line, the watchdog thread slept in OSSuspendThread from then on
// (no "recovered", no exit), and the main thread carried a pending suspend
// request that it could act on at any later point. Cemu suspends at once,
// which is why the report worked there.
//
// A priority-0 thread on core 1 preempts whatever runs there, so while it
// runs the main thread is READY (or blocked) with its registers saved in its
// OSThread - a fresh, exact context, read with plain memory reads and no
// waiting. The snapshot thread never blocks, so the main thread gets core 1
// back as soon as it returns.
bool g_bCore1SnapshotOk = false;   // HL2U: see HangReport
Snapshot_t g_HangSnap;
Snapshot_t g_HangSnapRender;
Snapshot_t g_HangSnapServant;   // HL2U: core2main's GX2/ProcUI servant (default thread)
OSThread   g_SnapThread __attribute__((aligned(16)));
uint8_t    g_SnapStack[16 * 1024] __attribute__((aligned(16)));
OSThread* volatile g_pSnapRender = NULL;
volatile bool g_bSnapDone = false;
bool          g_bSnapStuck = false;     // a snapshot thread never finished: no more

void SnapOne(OSThread* t, Snapshot_t& s) {
    memset(&s, 0, sizeof(s));
    // RUNNING here means on another core than this one: then the saved
    // context is from its last switch and the registers are stale.
    s.m_bStale = t->state == OS_THREAD_STATE_RUNNING;
    memcpy(&s.m_Context, &t->context, sizeof(OSContext));
    StackBounds(t, s.m_Context.gpr[1], s.m_nStackLo, s.m_nStackHi);
    WalkChain(s);
}

int SnapThread(int, const char**) {
    SnapOne(g_pMain, g_HangSnap);
    if (wiiu::servantActive() && wiiu::servantThread()) {
        // HL2U: core2main: the engine thread is often only waiting for a
        // forward; where the servant is (core 1; "may be stale" if running).
        SnapOne(wiiu::servantThread(), g_HangSnapServant);
    }
    OSThread* pRender = g_pSnapRender;
    if (pRender) {
        // HL2U: the MatQueue thread is on core 1; with the main thread on
        // another core (hl2u_qms_main_core) this thread started there and
        // moves over (at priority 0 it then preempts the MatQueue thread).
        const uint32_t nRenderCore = PinnedCore(pRender, kMainCore);
        // HL2U: not with core2main: a created thread does not move on the
        // console; the MatQueue thread's registers are then read from
        // core 2 and flagged "may be stale".
        if (OSGetCoreId() != nRenderCore && !wiiu::servantActive()) {
            wiiu::moveCurrentThreadToCore(nRenderCore);
        }
        SnapOne(pRender, g_HangSnapRender);
    }
#if defined(__powerpc__) || defined(__PPC__)
    __asm__ volatile("lwsync" ::: "memory");
#endif
    g_bSnapDone = true;
    return 0;
}

// True with g_HangSnap (and g_HangSnapRender if pRender) filled in.
bool TakeCore1Snapshot(OSThread* pRender) {
    if (g_bSnapStuck) {
        return false;
    }
    g_pSnapRender = pRender;
    g_bSnapDone = false;
    if (!OSCreateThread(&g_SnapThread, SnapThread, 0, NULL, g_SnapStack + sizeof(g_SnapStack),
                        sizeof(g_SnapStack), 0,
                        s_aCoreAffinity[PinnedCore(g_pMain, kMainCore)])) {
        return false;
    }
    OSSetThreadName(&g_SnapThread, "hl2u_wdsnap");
    OSResumeThread(&g_SnapThread);
    for (int i = 0; i < 1000 && !g_bSnapDone; ++i) {
        OSSleepTicks(OSMillisecondsToTicks(1));
    }
    if (!g_bSnapDone) {
        // Core 1 did not run a priority-0 thread for a second (interrupts
        // off?). Leave it; it finishes, or not, on its own.
        g_bSnapStuck = true;
        return false;
    }
    OSJoinThread(&g_SnapThread, NULL);  // it has only its return left
    return true;
}

void HangReport(uint32_t nAgeMs) {
    // HL2U: the raw dumps (HangDump) ran before this, from the watchdog
    // loop: the log sinks below can block (the SD card), so they come last.
    HL2U_LogSetEmergency();
    g_bTapEmergency = true;
    SnapRecent();
    HL2U_LogPrintf("HL2U: watchdog: HANG - no main-thread heartbeat for %u ms (heartbeats %u, "
                   "frames %u, last frame %u ms ago)\n", (unsigned)nAgeMs, (unsigned)g_nBeats,
                   (unsigned)g_nFrames,
                   g_nLastFrameMs ? (unsigned)(NowMs() - g_nLastFrameMs) : 0u);

    // Where the main thread (and the MatQueue thread, mat_queue_mode 2: the
    // main thread is often only waiting for it) is: read on core 1, above.
    // HL2U: no snapshot thread on core 1 any more (2026-12-12). With the main
    // thread hung on core 1 the watchdog never came back from creating and
    // resuming it there (the HANG line, then nothing, on every hardware
    // hang): core 1 was not taking the reschedule. The raw dump above reads
    // the saved contexts instead.
    OSThread* pRender = g_pRender;
    if (g_bCore1SnapshotOk && TakeCore1Snapshot(pRender)) {
        LogReport("watchdog", g_pMain, g_HangSnap, false);
        if (pRender) {
            HL2U_LogPrintf("HL2U: watchdog: render (MatQueue) thread:\n");
            LogReport("watchdog", pRender, g_HangSnapRender, false);
        }
        if (wiiu::servantActive() && wiiu::servantThread()) {
            HL2U_LogPrintf("HL2U: watchdog: GX2/ProcUI servant (core2main):\n");
            wiiu::servantLogState("watchdog");
            LogReport("watchdog", wiiu::servantThread(), g_HangSnapServant, false);
        }
    } else {
        HL2U_LogPrintf("HL2U: watchdog: no register snapshot (core 1 did not run the "
                       "snapshot thread)\n");
    }
    LogRecent("watchdog");
    LogGpuStatus("watchdog");
    HL2U_LogPrintf("HL2U: watchdog: end of report%s\n",
                   g_nExitMs > 0 ? "; leaving at the exit time if it does not recover" : "");
    HL2U_LogFlush();
    CrashBufFlushToSd("hl2u_hang");
}

// HL2U: is the main thread getting anywhere without heartbeats? A level load
// can go 50 s between loading-screen frames on the console (the first map
// change of a session; start-up's audio cache takes about a minute), and
// the exit time is shorter than that. Progress: the OS woke it (file reads,
// locks, sleeps) or charged it CPU time since the last look, or, if neither,
// two core-1 snapshots a second apart differ in stack pointer or back chain.
// A thread blocked for good (a deadlock) shows none of these; a spin loop
// shows the same stack every time.
struct Progress_t {
    uint64_t m_nWakes, m_nCpuNs;
    uint32_t m_nSp, m_Chain[4];
    int      m_nChain;
    bool     m_bSnap;
};

bool MainProgressed(Progress_t& last) {
    OSThread* m = g_pMain;
    const uint64_t nWakes = m->wakeCount;
    const uint64_t nCpu = m->coreTimeConsumedNs;
    bool bMoved = nWakes != last.m_nWakes || nCpu != last.m_nCpuNs;
    last.m_nWakes = nWakes;
    last.m_nCpuNs = nCpu;
    if (bMoved) {
        last.m_bSnap = false;
        return true;
    }
    if (!g_bCore1SnapshotOk || !TakeCore1Snapshot(NULL)) {
        return false;   // HL2U: no snapshot thread (see HangReport): no progress seen
    }
    const Snapshot_t& s = g_HangSnap;
    const int nChain = s.m_nChain < 4 ? s.m_nChain : 4;
    if (last.m_bSnap) {
        bMoved = s.m_Context.gpr[1] != last.m_nSp || nChain != last.m_nChain ||
                 memcmp(s.m_Chain, last.m_Chain, nChain * sizeof(uint32_t)) != 0;
    }
    last.m_bSnap = true;
    last.m_nSp = s.m_Context.gpr[1];
    last.m_nChain = nChain;
    memcpy(last.m_Chain, s.m_Chain, nChain * sizeof(uint32_t));
    return bMoved;
}

// HL2U: runs 3 and 5 froze with no dump at all, as they would if core 0 died with the
// watchdog on it. The rcon thread (core 2) dumps when the watchdog's own loop
// has stood still for 15 s (its loop is 250 ms; one round of its dump is far
// under that).
void WatchTheWatchdog() {
    static uint32_t s_nTicks = 0, s_nSinceMs = 0;
    static int s_nRounds = 0;
    if (!g_bWatchdogUp || g_bPaused || g_bEmergencyExitStarted || g_nBeatMs == 0) {
        s_nSinceMs = 0;
        return;
    }
    const uint32_t nNow = NowMs();
    if (s_nSinceMs == 0 || g_nWatchTicks != s_nTicks) {
        s_nTicks = g_nWatchTicks;
        s_nSinceMs = nNow;
        s_nRounds = 0;
        return;
    }
    if (s_nRounds < 3 && nNow - s_nSinceMs >= 15000u + 3000u * (uint32_t)s_nRounds) {
        DumpOpen();
        DumpLine("HL2U: hd: the watchdog on core 0 has not run for %u ms; dump from core %u",
                 (unsigned)(nNow - s_nSinceMs), (unsigned)OSGetCoreId());
        HangDump(nNow - g_nBeatMs, s_nRounds);
        ++s_nRounds;
    }
}

int WatchdogThread(int, const char**) {
    Progress_t progress;
    memset(&progress, 0, sizeof(progress));
    uint32_t nProgressMs = 0;       // last time the main thread got anywhere
    uint32_t nProgressCheckMs = 0;
    bool bBusyLogged = false;
    bool bReported = false;
    uint32_t nLongestGap = 0;
    uint32_t nLastBeats = 0, nLastBeatMs = 0;
    int nDumpRound = 0;
    DumpOpen();
    for (;;) {
        OSSleepTicks(OSMillisecondsToTicks(250));
        ++g_nWatchTicks;
        PrintExceptions("watchdog", false);
        const uint32_t nBeatMs = g_nBeatMs;
#if defined(__powerpc__) || defined(__PPC__)
        __asm__ volatile("lwsync" ::: "memory");
#endif
        const uint32_t nBeats = g_nBeats;
        if (nBeatMs == 0 || g_bPaused || g_bEmergencyExitStarted) {
            nLastBeatMs = nBeatMs;
            nLastBeats = nBeats;
            continue;
        }
        const uint32_t nNow = NowMs();
        const uint32_t nAge = nNow - nBeatMs;
        if (nBeats != nLastBeats) {
            // The main thread moved. Record how long it was gone.
            const uint32_t nGap = (nBeatMs >= nLastBeatMs) ? (nBeatMs - nLastBeatMs) : 0u;
            if (nLastBeatMs && nGap > nLongestGap && nGap >= 2000) {
                nLongestGap = nGap;
                HL2U_LogPrintf("HL2U: watchdog: longest main-thread gap so far %u ms\n",
                               (unsigned)nGap);
            }
            nDumpRound = 0;
            if (bReported) {
                HL2U_LogPrintf("HL2U: watchdog: main thread recovered after %u ms\n",
                               (unsigned)nGap);
                bReported = false;
                g_bTapEmergency = false;
                HL2U_LogClearEmergency();
            }
            nProgressMs = 0;
            bBusyLogged = false;
            nLastBeats = nBeats;
            nLastBeatMs = nBeatMs;
            continue;
        }
        // HL2U: the raw dump (no log sink, no lock) at the hang time and
        // every 2 s after it for 18 s - whether the main thread still wakes
        // (a retry loop) or not (a spin), where it was each time it was last
        // switched out, other threads piling up behind it - and only then
        // the report through the log sinks, which can block for good (the
        // SD card's fsync, 2026-12-12).
        if (!bReported && g_nHangMs > 0 && nAge >= (uint32_t)g_nHangMs) {
            bReported = true;
            HangDump(nAge, 0);
            nDumpRound = 1;
        }
        if (bReported && nDumpRound <= 10 && nAge >= (uint32_t)g_nHangMs + 2000u * nDumpRound) {
            if (nDumpRound == 10) {
                HangReport(nAge);
            } else {
                HangDump(nAge, nDumpRound);
            }
            ++nDumpRound;
        }
        if (bReported && nNow - nProgressCheckMs >= 1000) {
            nProgressCheckMs = nNow;
            if (MainProgressed(progress)) {
                nProgressMs = nNow;
            }
        }
        const uint32_t nStuck = nProgressMs ? nNow - nProgressMs : nAge;
        if (bReported && g_nExitMs > 0 && nAge >= (uint32_t)g_nExitMs &&
            nStuck < (uint32_t)g_nExitMs) {
            if (!bBusyLogged) {
                bBusyLogged = true;
                HL2U_LogPrintf("HL2U: watchdog: no heartbeat for %u ms, but the main thread is "
                               "still getting somewhere (a level load?) - not leaving\n",
                               (unsigned)nAge);
            }
            continue;
        }
        if (bReported && g_nExitMs > 0 && nAge >= (uint32_t)g_nExitMs) {
            char szWhy[64];
            snprintf(szWhy, sizeof(szWhy), "watchdog: hung %u s", (unsigned)(nAge / 1000));
            StartEmergencyExit(szWhy, LogGpuStatus("watchdog"));
        }
    }
    return 0;
}

// Crash handling.
OSContext      g_CrashContext __attribute__((aligned(16)));
OSThread*      g_pCrashThread = NULL;
volatile int   g_nCrashType = 0;
uint8_t        g_CrashStack[64 * 1024] __attribute__((aligned(16)));
Snapshot_t     g_CrashSnap;

const char* ExceptionName(int n) {
    return n == OS_EXCEPTION_TYPE_DSI ? "DSI (bad data access)" :
           n == OS_EXCEPTION_TYPE_ISI ? "ISI (bad instruction fetch)" :
           n == OS_EXCEPTION_TYPE_PROGRAM ? "PROGRAM (trap / illegal instruction)" : "?";
}

void ExcStage(uint32_t n) {
    ExcNote_t* p = g_pExcTaken;
    if (p) {
        p->m_nStage = n;
    }
}

void CrashEntry() {
    ExcStage(5);
    HL2U_LogSetEmergency();
    g_bTapEmergency = true;
    SnapRecent();
    CrashBufBegin();
    OSThread* t = g_pCrashThread;
    HL2U_LogPrintf("HL2U: crash: %s exception on core %u\n", ExceptionName(g_nCrashType),
                   (unsigned)OSGetCoreId());
    ExcStage(6);
    Snapshot_t& s = g_CrashSnap;
    memset(&s, 0, sizeof(s));
    memcpy(&s.m_Context, &g_CrashContext, sizeof(OSContext));
    StackBounds(t, s.m_Context.gpr[1], s.m_nStackLo, s.m_nStackHi);
    WalkChain(s);
    LogReport("crash", t, s, true);
    LogRecent("crash");
    const bool bGpuHung = LogGpuStatus("crash");
    HL2U_LogPrintf("HL2U: crash: end of report\n");
    HL2U_LogFlush();
    ExcStage(7);
    CrashBufFlushToSd("hl2u_crash");
    ExcStage(8);
    char szWhy[64];
    snprintf(szWhy, sizeof(szWhy), "crash: %s", ExceptionName(g_nCrashType));
    StartEmergencyExit(szWhy, bGpuHung);
    for (;;) {
        OSSleepTicks(OSSecondsToTicks(1));
    }
}

// std::terminate (an uncaught C++ exception): the same report and the same
// way out as a crash. libstdc++'s default handler calls abort(), which on the
// console halts it whole - no log line, a power-cycle (2026-12-10: an
// uncaught std::bad_alloc in a level load).
Snapshot_t g_TermSnap;

void OnTerminate() {
    if (__sync_lock_test_and_set(&g_bCrashing, 1)) {
        abort();
    }
    HL2U_LogSetEmergency();
    g_bTapEmergency = true;
    SnapRecent();
    CrashBufBegin();
    OSThread* t = OSGetCurrentThread();
    const std::type_info* pType = abi::__cxa_current_exception_type();
    HL2U_LogPrintf("HL2U: crash: std::terminate on core %u (uncaught %s)\n",
                   (unsigned)OSGetCoreId(), pType ? pType->name() : "nothing");
    Snapshot_t& s = g_TermSnap;
    memset(&s, 0, sizeof(s));
    s.m_Context.gpr[1] = (uint32_t)(uintptr_t)__builtin_frame_address(0);
    s.m_Context.srr0 = (uint32_t)(uintptr_t)&OnTerminate;
    StackBounds(t, s.m_Context.gpr[1], s.m_nStackLo, s.m_nStackHi);
    WalkChain(s);
    LogReport("crash", t, s, false);
    LogRecent("crash");
    const bool bGpuHung = LogGpuStatus("crash");
    HL2U_LogPrintf("HL2U: crash: end of report\n");
    HL2U_LogFlush();
    CrashBufFlushToSd("hl2u_crash");
    StartEmergencyExit("crash: std::terminate", bGpuHung);
    for (;;) {
        OSSleepTicks(OSSecondsToTicks(1));
    }
}

Snapshot_t g_FatalSnap;

extern "C" void HL2U_WriteFatalCrash(const char* pszKind, const char* pszMsg) {
    if (__sync_lock_test_and_set(&g_bCrashing, 1)) {
        return;
    }
    HL2U_LogSetEmergency();
    g_bTapEmergency = true;
    SnapRecent();
    CrashBufBegin();
    OSThread* t = OSGetCurrentThread();
    HL2U_LogPrintf("HL2U: crash: %s on core %u: %s\n",
                   pszKind && pszKind[0] ? pszKind : "fatal",
                   (unsigned)OSGetCoreId(),
                   pszMsg && pszMsg[0] ? pszMsg : "(no message)");
    Snapshot_t& s = g_FatalSnap;
    memset(&s, 0, sizeof(s));
    s.m_Context.gpr[1] = (uint32_t)(uintptr_t)__builtin_frame_address(0);
    s.m_Context.srr0 = (uint32_t)(uintptr_t)&HL2U_WriteFatalCrash;
    StackBounds(t, s.m_Context.gpr[1], s.m_nStackLo, s.m_nStackHi);
    WalkChain(s);
    LogReport("crash", t, s, false);
    LogRecent("crash");
    LogGpuStatus("crash");
    HL2U_LogPrintf("HL2U: crash: end of report\n");
    HL2U_LogFlush();
    CrashBufFlushToSd("hl2u_crash");
}

extern "C" void HL2U_DebugHeartbeat(void) {
    wiiu::debugHeartbeat();
}

BOOL CrashCommon(OSContext* pContext, int nType) {
    const uint32_t nNote = __sync_fetch_and_add(&g_nExcCount, 1);
    ExcNote_t* pNote = nNote < kExcNotes ? &g_ExcNotes[nNote] : NULL;
    if (pNote) {
        pNote->m_nType = (uint32_t)nType;
        pNote->m_nCore = OSGetCoreId();
        pNote->m_nTime = (uint32_t)OSGetTime();
        pNote->m_nSrr0 = pContext->srr0;
        pNote->m_nSrr1 = pContext->srr1;
        pNote->m_nDar = pContext->dar;
        pNote->m_nDsisr = pContext->dsisr;
        pNote->m_nLr = pContext->lr;
        pNote->m_nSp = pContext->gpr[1];
        pNote->m_pThread = OSGetCurrentThread();
        pNote->m_nStage = 1;
    }
    if (__sync_lock_test_and_set(&g_bCrashing, 1)) {
        if (pNote) {
            pNote->m_nStage = 4;
        }
        return FALSE;   // a second one: the OS's own handling
    }
    g_pExcTaken = pNote;
    memcpy(&g_CrashContext, pContext, sizeof(OSContext));
    ExcStage(2);
    g_pCrashThread = OSGetCurrentThread();
    // HL2U: core2main - the GX2 servant itself crashed: nothing can be
    // forwarded to it any more.
    if (wiiu::servantActive() && g_pCrashThread == wiiu::servantThread()) {
        wiiu::servantDisable();
    }
    g_nCrashType = nType;
    // Resume the thread at CrashEntry on the crash stack, with a zeroed back
    // chain word at the top so nothing walks off it.
    uint32_t sp = (uint32_t)(uintptr_t)(g_CrashStack + sizeof(g_CrashStack) - 64);
    *(uint32_t*)sp = 0;
    pContext->gpr[1] = sp;
    pContext->srr0 = (uint32_t)(uintptr_t)&CrashEntry;
    pContext->lr = 0;
    ExcStage(3);
    return TRUE;
}

BOOL OnDSI(OSContext* c) { return CrashCommon(c, OS_EXCEPTION_TYPE_DSI); }
BOOL OnISI(OSContext* c) { return CrashCommon(c, OS_EXCEPTION_TYPE_ISI); }
BOOL OnProgram(OSContext* c) { return CrashCommon(c, OS_EXCEPTION_TYPE_PROGRAM); }

void StatusReport() {
    const uint32_t nNow = NowMs();
    HL2U_LogPrintf("HL2U: rcon: status: heartbeat %u ms ago (%u beats), frames %u (last %u ms "
                   "ago), watchdog %s hang %d ms exit %d ms, clients %d, queued %u\n",
                   g_nBeatMs ? (unsigned)(nNow - g_nBeatMs) : 0u, (unsigned)g_nBeats,
                   (unsigned)g_nFrames, g_nLastFrameMs ? (unsigned)(nNow - g_nLastFrameMs) : 0u,
                   g_bPaused ? "paused" : g_nBeatMs ? "armed" : "not armed",
                   (int)g_nHangMs, (int)g_nExitMs, (int)g_nClients,
                   g_nQueueHead - g_nQueueTail);
    HL2U_LogPrintf("HL2U: rcon: status: gpu last submitted %llu, retired %llu\n",
                   (unsigned long long)GX2GetLastSubmittedTimeStamp(),
                   (unsigned long long)GX2GetRetiredTimeStamp());
}

OSThread g_RconThread __attribute__((aligned(16)));
uint8_t  g_RconStack[64 * 1024] __attribute__((aligned(16)));
OSThread g_WatchdogThread __attribute__((aligned(16)));
uint8_t  g_WatchdogStack[32 * 1024] __attribute__((aligned(16)));
bool     g_bKitUp = false;
bool     g_bRconThreadUp = false;


} // namespace

namespace wiiu {

void debugKitInit() {
    if (g_bKitUp) {
        return;
    }
    g_bKitUp = true;
    g_pMain = OSGetCurrentThread();
    OSFastMutex_Init(&g_TapMutex, "hl2u_tap");
    OSFastMutex_Init(&g_QueueMutex, "hl2u_rconq");
    OSFastMutex_Init(&g_BlobMutex, "hl2u_blob");
    for (int i = 0; i < kMaxClients; ++i) {
        g_Clients[i].m_nFd = -1;
        g_Clients[i].m_iBlob = -1;
    }
    WHBAddLogHandler(TapHandler);
    g_bTapUp = true;

    // The map file's switches, read straight off the card: this runs before
    // the engine's filesystem exists.
#if defined(HL2U_HW_RELEASE)
    bool bRcon = false;
#else
    bool bRcon = true;
#endif
    bool bWatchdog = true, bCrash = true;
    bool bCore2Main = false;
    char szMap[512] = { 0 };
    {
        char szPath[256];
        snprintf(szPath, sizeof(szPath), "%s/" HL2U_SD_DIR "/hl2u_map.txt", WHBGetSdCardMountPath());
        if (FILE* fp = fopen(szPath, "r")) {
            const size_t n = fread(szMap, 1, sizeof(szMap) - 1, fp);
            szMap[n] = '\0';
            fclose(fp);
#if defined(HL2U_HW_RELEASE)
            bRcon = HasWord(szMap, "rcon") && !HasWord(szMap, "norcon");
#else
            bRcon = !HasWord(szMap, "norcon");
#endif
            bWatchdog = !HasWord(szMap, "nowatchdog");
            bCrash = !HasWord(szMap, "nocrashhandler");
            bCore2Main = HasWord(szMap, "core2main") || HasWord(szMap, "coremove");
        }
    }

    if (bCrash) {
        std::set_terminate(OnTerminate);
        OSSetExceptionCallbackEx(OS_EXCEPTION_MODE_GLOBAL_ALL_CORES, OS_EXCEPTION_TYPE_DSI, OnDSI);
        OSSetExceptionCallbackEx(OS_EXCEPTION_MODE_GLOBAL_ALL_CORES, OS_EXCEPTION_TYPE_ISI, OnISI);
        OSSetExceptionCallbackEx(OS_EXCEPTION_MODE_GLOBAL_ALL_CORES, OS_EXCEPTION_TYPE_PROGRAM,
                                 OnProgram);
    }
    if (bWatchdog &&
        OSCreateThread(&g_WatchdogThread, WatchdogThread, 0, NULL,
                       g_WatchdogStack + sizeof(g_WatchdogStack), sizeof(g_WatchdogStack), 1,
                       OS_THREAD_ATTRIB_AFFINITY_CPU0)) {
        OSSetThreadName(&g_WatchdogThread, "hl2u_watchdog");
        OSResumeThread(&g_WatchdogThread);
        g_bWatchdogUp = true;
    } else {
        bWatchdog = false;
    }
    g_bRconEnabled = bRcon;
    // HL2U: core2main puts the engine thread on core 2 at priority 16; this
    // thread (priority 20) would only run when it blocks. Core 0 then.
    if (OSCreateThread(&g_RconThread, RconThread, 0, NULL, g_RconStack + sizeof(g_RconStack),
                       sizeof(g_RconStack), 20,
                       bCore2Main ? OS_THREAD_ATTRIB_AFFINITY_CPU0 : OS_THREAD_ATTRIB_AFFINITY_CPU2)) {
        OSSetThreadName(&g_RconThread, "hl2u_rcon");
        OSResumeThread(&g_RconThread);
        g_bRconThreadUp = true;
    }
    HL2U_LogPrintf("HL2U: dbg: debug kit up: remote console %s (TCP %u), watchdog %s "
                   "(hang %d s, exit %d s), crash handler %s\n",
                   bRcon ? "on" :
#if defined(HL2U_HW_RELEASE)
                   "off (release default; add 'rcon' to hl2u_map.txt or run hl2u_rcon 1)",
#else
                   "off (norcon)",
#endif
                   (unsigned)kPort,
                   bWatchdog ? "on" : "off", g_nHangMs / 1000, g_nExitMs / 1000,
                   bCrash ? "on" : "off (nocrashhandler)");
    HL2U_LogPrintf("HL2U: dbg: anchor HL2U_LogPrintf=0x%08x\n",
                   (unsigned)(uintptr_t)&HL2U_LogPrintf);
}

void debugMainThreadMoved(uint32_t nCore) {
    // HL2U: the remote console's thread stays on core 2. This used to move it
    // to core 0 (OSSetThreadAffinity on another thread, usually blocked in a
    // socket call) the first time the main thread reached core 2; on the
    // console that froze the whole system right there (2026-12-11, first
    // coremove run: last line "gx2 owner: released", no core-move line, no
    // watchdog). Changing another thread's state across cores already hung
    // here once (OSSuspendThread, see SnapThread). The main thread blocks on
    // the queue every frame, so the console thread still gets core 2 time.
    (void)nCore;
}

void debugSetMainThread(OSThread* pThread) {
    g_pMain = pThread;
    HL2U_LogPrintf("HL2U: dbg: main thread %p registered with the watchdog / emergency exit\n",
                   (void*)pThread);
}

void debugSuspendRenderThread() {
    OSThread* pRender = g_pRender;
    if (pRender && pRender != OSGetCurrentThread()) {
        OSSuspendThread(pRender);
    }
}

void debugSetRenderThread(OSThread* pThread) {
    g_pRender = pThread;
    HL2U_LogPrintf("HL2U: dbg: render thread %p registered with the watchdog / emergency exit\n",
                   (void*)pThread);
}

void debugHeartbeat() {
    HL2U_Crumb(HL2U_CRUMB_ID('B', 'e', 'a', 't'), g_nBeats);
    g_nBeatMs = NowMs() | 1u;   // never 0 once armed
#if defined(__powerpc__) || defined(__PPC__)
    __asm__ volatile("lwsync" ::: "memory");
#endif
    ++g_nBeats;
}

void debugFrameTick() {
    g_nLastFrameMs = NowMs() | 1u;
#if defined(__powerpc__) || defined(__PPC__)
    __asm__ volatile("lwsync" ::: "memory");
#endif
    ++g_nFrames;
}

void setRemoteCommandHandler(void (*pfnExecute)(const char*)) {
    g_pfnExecute = pfnExecute;
}

void pumpRemoteCommands() {
    if (!g_bKitUp) {
        return;
    }
    char szLine[kQueueLen];
    for (int i = 0; i < 8; ++i) {
        // Console commands wait for a handler (the engine's command buffer);
        // the kit's own actions do not.
        if (!g_pfnExecute) {
            OSFastMutex_Lock(&g_QueueMutex);
            const bool bOwn = g_nQueueHead != g_nQueueTail &&
                              g_Queue[g_nQueueTail % kQueueLines][0] == '\x01';
            OSFastMutex_Unlock(&g_QueueMutex);
            if (!bOwn) {
                return;
            }
        }
        if (!QueuePop(szLine)) {
            return;
        }
        if (szLine[0] == '\x01') {
            if (strncmp(szLine + 1, "launch ", 7) == 0) {
                HL2U_LogPrintf("HL2U: rcon: launching sd:/%s\n", szLine + 8);
                HL2U_LogFlush();
                if (!HL2U_RelaunchHomebrew(szLine + 8)) {
                    HL2U_LogPrintf("HL2U: rcon: launch failed; still running\n");
                }
            } else if (strcmp(szLine + 1, "quit") == 0) {
                HL2U_ExitToSystemMenu("remote console !quit");
            }
            continue;
        }
        HL2U_LogPrintf("HL2U: rcon: > %s\n", szLine);
        g_pfnExecute(szLine);
    }
}

void setRemoteConsoleEnabled(bool bEnabled) {
    if (g_bRconEnabled != bEnabled) {
        g_bRconEnabled = bEnabled;
        HL2U_LogPrintf("HL2U: rcon: remote console %s\n", bEnabled ? "on" : "off");
    }
}

void setWatchdog(int nHangSeconds, int nExitSeconds) {
    g_nHangMs = nHangSeconds > 0 ? nHangSeconds * 1000 : 0;
    g_nExitMs = nExitSeconds > 0 ? nExitSeconds * 1000 : 0;
}

void watchdogPause(bool bPaused) {
    g_bPaused = bPaused;
    if (!bPaused && g_nBeatMs) {
        g_nBeatMs = NowMs() | 1u;   // the time in the background is not a hang
    }
}

bool remoteSendBlob(const char* pszName, void* pData, uint32_t nBytes) {
    if (!g_bKitUp || !pData) {
        free(pData);
        return false;
    }
    OSFastMutex_Lock(&g_BlobMutex);
    int iFree = -1;
    for (int i = 0; i < kMaxBlobs; ++i) {
        if (!g_Blobs[i].m_pData) {
            iFree = i;
            break;
        }
    }
    const int nClients = g_nClients;
    if (nClients <= 0 || iFree < 0) {
        OSFastMutex_Unlock(&g_BlobMutex);
        free(pData);
        if (nClients > 0) {
            HL2U_LogPrintf("HL2U: rcon: %s not sent: %d transfers already queued\n", pszName,
                           kMaxBlobs);
        }
        return false;
    }
    Blob_t& b = g_Blobs[iFree];
    b.m_nSeq = g_nBlobSeqNext++;
    strncpy(b.m_szName, pszName, sizeof(b.m_szName) - 1);
    b.m_szName[sizeof(b.m_szName) - 1] = '\0';
    for (char* p = b.m_szName; *p; ++p) {
        if ((unsigned char)*p <= ' ') {
            *p = '_';
        }
    }
    b.m_pData = (uint8_t*)pData;
    b.m_nSize = nBytes;
    b.m_nRefs = nClients;
    OSFastMutex_Unlock(&g_BlobMutex);
    return true;
}

int remoteClientCount() {
    return g_nClients;
}

}  // namespace wiiu

extern "C" void HL2U_Crumb(unsigned int nId, unsigned int nArg) {
    const uint32_t i = __sync_fetch_and_add(&g_nCrumbHead, 1) & (kCrumbs - 1);
    Crumb_t& k = g_Crumbs[i];
    k.m_nTime = (uint32_t)OSGetTime();
    k.m_pThread = OSGetCurrentThread();
    k.m_nId = nId;
    k.m_nArg = nArg;
}

//------------------------------------------------------------------------------
// HL2U: who has interrupts off on each core (2026-12-12 hang hunt). Every hang
// dump so far shows the main thread RUNNING with a context frozen at a random
// point and core 1 answering no reschedule: core 1 is spinning with
// interrupts disabled. The link wraps (-Wl,--wrap, engine_port/CMakeLists.txt)
// the uninterruptible spinlock and OSDisableInterrupts so the dump can say
// which lock, taken by whom and from where, each core is inside.
//------------------------------------------------------------------------------
#include <coreinit/interrupts.h>
#include <coreinit/spinlock.h>

extern "C" {
struct alignas(32) HL2UIrqSlot_t {
    volatile uint32_t m_nDepth;     // nesting of the wrapped calls on this core
    void* volatile    m_pLock;      // last spinlock acquired (NULL: OSDisableInterrupts)
    OSThread* volatile m_pThread;
    volatile uint32_t m_nCaller;
    volatile uint32_t m_nTime;
    volatile uint32_t m_nAcquired;  // 0=spinning, 1=held, 2=releasing, 3=released
};
HL2UIrqSlot_t g_HL2UIrq[3];

BOOL __real_OSUninterruptibleSpinLock_Acquire(OSSpinLock* p);
BOOL __real_OSUninterruptibleSpinLock_Release(OSSpinLock* p);
BOOL __real_OSDisableInterrupts(void);
BOOL __real_OSRestoreInterrupts(BOOL b);

const void* HL2U_IrqSlot(int nCore) {
    return &g_HL2UIrq[nCore % 3];
}

static inline HL2UIrqSlot_t& IrqSlot() {
    return g_HL2UIrq[OSGetCoreId() % 3];
}

BOOL __wrap_OSUninterruptibleSpinLock_Acquire(OSSpinLock* p) {
    HL2UIrqSlot_t& s = IrqSlot();
    s.m_pLock = p;
    s.m_pThread = OSGetCurrentThread();
    s.m_nCaller = (uint32_t)(uintptr_t)__builtin_return_address(0);
    s.m_nTime = (uint32_t)OSGetTime();
    s.m_nAcquired = 0;
    ++s.m_nDepth;
    const BOOL r = __real_OSUninterruptibleSpinLock_Acquire(p);
    s.m_nAcquired = 1;
    return r;
}

BOOL __wrap_OSUninterruptibleSpinLock_Release(OSSpinLock* p) {
    HL2UIrqSlot_t& s = IrqSlot();
    if (s.m_nDepth) {
        --s.m_nDepth;
    }
    s.m_nAcquired = 2;
    const BOOL r = __real_OSUninterruptibleSpinLock_Release(p);
    if (s.m_nAcquired == 2u) {
        s.m_nAcquired = 3u;
    }
    return r;
}

BOOL __wrap_OSDisableInterrupts(void) {
    const BOOL r = __real_OSDisableInterrupts();
    HL2UIrqSlot_t& s = IrqSlot();
    s.m_pLock = NULL;
    s.m_pThread = OSGetCurrentThread();
    s.m_nCaller = (uint32_t)(uintptr_t)__builtin_return_address(0);
    s.m_nTime = (uint32_t)OSGetTime();
    s.m_nAcquired = 1;
    ++s.m_nDepth;
    return r;
}

BOOL __wrap_OSRestoreInterrupts(BOOL b) {
    HL2UIrqSlot_t& s = IrqSlot();
    if (s.m_nDepth) {
        --s.m_nDepth;
    }
    return __real_OSRestoreInterrupts(b);
}
} // extern "C"
