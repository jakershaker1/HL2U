//=============================================================================
// appsystem_group.cpp - the CAppSystemGroups docs/ENGINE_BRINGUP.md section 9
// decided on, and section 9.4 task 2 put on the boot path.
//
// main() drives both through Startup()/Shutdown(), the pair Valve documents as
// "use this version in cases where you can't control the main loop and expect
// to be ticked" (IAppSystemGroup.h). It does not call Run(): main.cpp keeps
// its own while (wiiu::isRunning()) loop, so Main() is unreachable here.
//
// WHY A GROUP AT ALL (section 9.2 has the measurements)
//
//   The systems are Valve's own IAppSystems and they already performed the
//   Connect/Init protocol when main.cpp called it by hand. What the group adds
//   are three properties of CAppSystemGroup rather than of any system:
//
//     1. A factory with a QueryInterface fallback. CAppSystemGroup::FindSystem
//        asks every registered system QueryInterface( pName ) when a name is
//        not in its dictionary. vguimatsurface registers exactly one version
//        string (VGUI_SURFACE_INTERFACE_VERSION, MatSystemSurface.cpp:146) and
//        answers MAT_SYSTEM_SURFACE_INTERFACE_VERSION only from its own
//        QueryInterface override (MatSystemSurface.cpp:291). tier1's static
//        factory cannot see that, so ConnectTier3Libraries handed
//        Sys_GetFactoryThis() left tier3's g_pMatSystemSurface NULL - and
//        CEngineAPI::Connect hard-fails on exactly that pointer. Handed this
//        group's factory (which CTier3AppSystem::Connect is, below), it
//        resolves.
//     2. A parent. CEngineAPI::RunListenServer builds a CModAppSystemGroup
//        whose parent is StartupInfo_t::m_pParentAppSystemGroup.
//     3. An ordered list, a reverse-order teardown, and ReportStartupFailure
//        naming the stage and the system when something fails.
//
// WHY TWO GROUPS, NOT ONE
//
//   CAppSystemGroup::Startup is one call: Create, Connect every system,
//   PreInit, Init every system. There is no stopping between systems. With the
//   filesystem and the material system in the same list, the first file main()
//   reads would have to wait for materials, vgui2 and vguimatsurface to Init,
//   which moves four things main.cpp orders on purpose:
//
//     - snd::Init runs before the material system "so a failure here is
//       unambiguously an audio failure";
//     - the BSP probe and load run before it "so a fault in it is
//       unambiguously a BSP fault";
//     - hl2u_map.txt's "vguimessages" word appends -vguimessages to the command
//       line, and CVGui::Init is the only reader of that parameter
//       (vgui.cpp:1162) - it would already have run;
//     - the "before material system" memory checkpoint would measure nothing.
//
//   Valve's launcher has the same problem and solves it the same way:
//   CSteamApplication (appframework/posixapp.cpp) is a group of two systems -
//   the cvar factory and the filesystem - and it is the *parent* of
//   CSourceAppSystemGroup, whose own list (launcher.cpp:668) has no filesystem
//   in it; FindSystem reaches the parent's. So:
//
//     CHL2UBaseAppSystemGroup  cvar, filesystem; PreInit mounts the search
//                              paths. Started where main.cpp used to call
//                              BringUpCvarSystem + BringUpFileSystem.
//     CHL2UAppSystemGroup      input, materials, [datacache x3, studiorender,
//                              vphysics], vguimatsurface, vgui2. Parent: the
//                              base group. Started where main.cpp used to
//                              call BringUpMaterialSystem.
//
// WHAT IS DELIBERATELY NOT ADOPTED
//
//   CSourceAppSystemGroup itself (launcher/launcher.cpp, which no target
//   compiles) and CEngineAPI::OnStartup. OnStartup's four steps are
//   game->Init, videomode->Init, InitRegistry and materials->ModInit +
//   InitMaterialSystemConfig; section 9.4 tasks 6 and 7 re-open the first and
//   last on their own terms. main.cpp still runs everything the material
//   system needs *after* Init itself, after this group's Startup():
//   AllowThreading, ModInit and the config (task 7, section 9.9), SetMode,
//   and Host_Init's UpdateConfig.
//=============================================================================

#include "engine/appsystem_group.h"

#include "appframework/IAppSystemGroup.h"
#include "appframework/IAppSystem.h"
#include "interface.h"
#include "tier0/dbg.h"
#include "tier0/icommandline.h"
#include "tier1/strtools.h"

#include "icvar.h"
#include "vstdlib/cvar.h"
#include "filesystem.h"
#include "inputsystem/iinputsystem.h"
#include "materialsystem/imaterialsystem.h"
#include "datacache/idatacache.h"
#include "datacache/imdlcache.h"
#include "istudiorender.h"
#include "vphysics_interface.h"
#include "vgui/ISurface.h"
#include "vgui/IVGui.h"
#include "filesystem_init.h"
#include <whb/sdcard.h>
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

namespace
{
    bool FileExists( const char *pszPath )
    {
        struct stat st;
        return pszPath && stat( pszPath, &st ) == 0;
    }

    void EnsureDir( const char *pszPath )
    {
        if ( pszPath && pszPath[0] )
            mkdir( pszPath, 0777 );
    }

    void WriteTaggedFileIfNeeded( const char *pszPath, const char *pszTag,
                                  const char *pszContent, bool bOnlyIfMissing )
    {
        if ( !pszPath || !pszContent )
            return;

        if ( FILE *fp = fopen( pszPath, "rb" ) )
        {
            if ( bOnlyIfMissing || !pszTag || !pszTag[0] )
            {
                fclose( fp );
                return;
            }
            char szHead[64] = { 0 };
            const size_t nHead = fread( szHead, 1, sizeof( szHead ) - 1, fp );
            szHead[nHead] = '\0';
            if ( strncmp( szHead, pszTag, strlen( pszTag ) ) != 0 )
            {
                fclose( fp );
                return;
            }
            fseek( fp, 0, SEEK_END );
            const long nSize = ftell( fp );
            const size_t nExpected = strlen( pszContent );
            if ( nSize == (long)nExpected )
            {
                rewind( fp );
                char szExisting[8192];
                if ( nExpected < sizeof( szExisting ) &&
                     fread( szExisting, 1, nExpected, fp ) == nExpected &&
                     memcmp( szExisting, pszContent, nExpected ) == 0 )
                {
                    fclose( fp );
                    return;
                }
            }
            fclose( fp );
        }

        if ( FILE *fp = fopen( pszPath, "wb" ) )
        {
            fwrite( pszContent, 1, strlen( pszContent ), fp );
            fflush( fp );
            fsync( fileno( fp ) );
            fclose( fp );
        }
    }

    // Embedded layout of assets/resource/OptionsSubWiiU.res so an unmodified
    // Steam Half-Life 2 drop-in (or a flat SD directory without manual file
    // copies) always has the Options -> Wii U tab laid out properly.
    static const char kOptionsSubWiiURes[] =
        "// HL2U-AUTO-RES\n"
        "\"Resource/OptionsSubWiiU.res\"\n"
        "{\n"
        "\t\"OverlayLabel\"\n"
        "\t{\n"
        "\t\t\"ControlName\"\t\"Label\"\n"
        "\t\t\"fieldName\"\t\"OverlayLabel\"\n"
        "\t\t\"xpos\"\t\"16\"\n"
        "\t\t\"ypos\"\t\"16\"\n"
        "\t\t\"wide\"\t\"136\"\n"
        "\t\t\"tall\"\t\"24\"\n"
        "\t\t\"autoResize\"\t\"0\"\n"
        "\t\t\"pinCorner\"\t\"0\"\n"
        "\t\t\"visible\"\t\"1\"\n"
        "\t\t\"enabled\"\t\"1\"\n"
        "\t\t\"tabPosition\"\t\"0\"\n"
        "\t\t\"labelText\"\t\"Debug overlay\"\n"
        "\t\t\"textAlignment\"\t\"west\"\n"
        "\t}\n"
        "\t\"OverlayCombo\"\n"
        "\t{\n"
        "\t\t\"ControlName\"\t\"ComboBox\"\n"
        "\t\t\"fieldName\"\t\"OverlayCombo\"\n"
        "\t\t\"xpos\"\t\"156\"\n"
        "\t\t\"ypos\"\t\"16\"\n"
        "\t\t\"wide\"\t\"130\"\n"
        "\t\t\"tall\"\t\"24\"\n"
        "\t\t\"autoResize\"\t\"0\"\n"
        "\t\t\"pinCorner\"\t\"0\"\n"
        "\t\t\"visible\"\t\"1\"\n"
        "\t\t\"enabled\"\t\"1\"\n"
        "\t\t\"tabPosition\"\t\"1\"\n"
        "\t\t\"textHidden\"\t\"0\"\n"
        "\t\t\"editable\"\t\"0\"\n"
        "\t}\n"
        "\t\"FlashlightCheck\"\n"
        "\t{\n"
        "\t\t\"ControlName\"\t\"CheckButton\"\n"
        "\t\t\"fieldName\"\t\"FlashlightCheck\"\n"
        "\t\t\"xpos\"\t\"16\"\n"
        "\t\t\"ypos\"\t\"52\"\n"
        "\t\t\"wide\"\t\"230\"\n"
        "\t\t\"tall\"\t\"24\"\n"
        "\t\t\"autoResize\"\t\"0\"\n"
        "\t\t\"pinCorner\"\t\"0\"\n"
        "\t\t\"visible\"\t\"1\"\n"
        "\t\t\"enabled\"\t\"1\"\n"
        "\t\t\"tabPosition\"\t\"2\"\n"
        "\t\t\"labelText\"\t\"Flashlight beam\"\n"
        "\t\t\"textAlignment\"\t\"west\"\n"
        "\t}\n"
        "\t\"ShadowsCheck\"\n"
        "\t{\n"
        "\t\t\"ControlName\"\t\"CheckButton\"\n"
        "\t\t\"fieldName\"\t\"ShadowsCheck\"\n"
        "\t\t\"xpos\"\t\"16\"\n"
        "\t\t\"ypos\"\t\"86\"\n"
        "\t\t\"wide\"\t\"230\"\n"
        "\t\t\"tall\"\t\"24\"\n"
        "\t\t\"autoResize\"\t\"0\"\n"
        "\t\t\"pinCorner\"\t\"0\"\n"
        "\t\t\"visible\"\t\"1\"\n"
        "\t\t\"enabled\"\t\"1\"\n"
        "\t\t\"tabPosition\"\t\"3\"\n"
        "\t\t\"labelText\"\t\"Dynamic shadows\"\n"
        "\t\t\"textAlignment\"\t\"west\"\n"
        "\t}\n"
        "\t\"DetailPropsCheck\"\n"
        "\t{\n"
        "\t\t\"ControlName\"\t\"CheckButton\"\n"
        "\t\t\"fieldName\"\t\"DetailPropsCheck\"\n"
        "\t\t\"xpos\"\t\"16\"\n"
        "\t\t\"ypos\"\t\"120\"\n"
        "\t\t\"wide\"\t\"230\"\n"
        "\t\t\"tall\"\t\"24\"\n"
        "\t\t\"autoResize\"\t\"0\"\n"
        "\t\t\"pinCorner\"\t\"0\"\n"
        "\t\t\"visible\"\t\"1\"\n"
        "\t\t\"enabled\"\t\"1\"\n"
        "\t\t\"tabPosition\"\t\"4\"\n"
        "\t\t\"labelText\"\t\"Detail props (grass)\"\n"
        "\t\t\"textAlignment\"\t\"west\"\n"
        "\t}\n"
        "\t\"ParticlesCheck\"\n"
        "\t{\n"
        "\t\t\"ControlName\"\t\"CheckButton\"\n"
        "\t\t\"fieldName\"\t\"ParticlesCheck\"\n"
        "\t\t\"xpos\"\t\"16\"\n"
        "\t\t\"ypos\"\t\"154\"\n"
        "\t\t\"wide\"\t\"230\"\n"
        "\t\t\"tall\"\t\"24\"\n"
        "\t\t\"autoResize\"\t\"0\"\n"
        "\t\t\"pinCorner\"\t\"0\"\n"
        "\t\t\"visible\"\t\"1\"\n"
        "\t\t\"enabled\"\t\"1\"\n"
        "\t\t\"tabPosition\"\t\"5\"\n"
        "\t\t\"labelText\"\t\"Particles\"\n"
        "\t\t\"textAlignment\"\t\"west\"\n"
        "\t}\n"
        "\t\"BloomCheck\"\n"
        "\t{\n"
        "\t\t\"ControlName\"\t\"CheckButton\"\n"
        "\t\t\"fieldName\"\t\"BloomCheck\"\n"
        "\t\t\"xpos\"\t\"16\"\n"
        "\t\t\"ypos\"\t\"188\"\n"
        "\t\t\"wide\"\t\"230\"\n"
        "\t\t\"tall\"\t\"24\"\n"
        "\t\t\"autoResize\"\t\"0\"\n"
        "\t\t\"pinCorner\"\t\"0\"\n"
        "\t\t\"visible\"\t\"1\"\n"
        "\t\t\"enabled\"\t\"1\"\n"
        "\t\t\"tabPosition\"\t\"6\"\n"
        "\t\t\"labelText\"\t\"Bloom / post-process\"\n"
        "\t\t\"textAlignment\"\t\"west\"\n"
        "\t}\n"
        "\t\"DynamicLightsCheck\"\n"
        "\t{\n"
        "\t\t\"ControlName\"\t\"CheckButton\"\n"
        "\t\t\"fieldName\"\t\"DynamicLightsCheck\"\n"
        "\t\t\"xpos\"\t\"16\"\n"
        "\t\t\"ypos\"\t\"222\"\n"
        "\t\t\"wide\"\t\"230\"\n"
        "\t\t\"tall\"\t\"24\"\n"
        "\t\t\"autoResize\"\t\"0\"\n"
        "\t\t\"pinCorner\"\t\"0\"\n"
        "\t\t\"visible\"\t\"1\"\n"
        "\t\t\"enabled\"\t\"1\"\n"
        "\t\t\"tabPosition\"\t\"7\"\n"
        "\t\t\"labelText\"\t\"Dynamic lights\"\n"
        "\t\t\"textAlignment\"\t\"west\"\n"
        "\t}\n"
        "\t\"DecalsCheck\"\n"
        "\t{\n"
        "\t\t\"ControlName\"\t\"CheckButton\"\n"
        "\t\t\"fieldName\"\t\"DecalsCheck\"\n"
        "\t\t\"xpos\"\t\"262\"\n"
        "\t\t\"ypos\"\t\"52\"\n"
        "\t\t\"wide\"\t\"230\"\n"
        "\t\t\"tall\"\t\"24\"\n"
        "\t\t\"autoResize\"\t\"0\"\n"
        "\t\t\"pinCorner\"\t\"0\"\n"
        "\t\t\"visible\"\t\"1\"\n"
        "\t\t\"enabled\"\t\"1\"\n"
        "\t\t\"tabPosition\"\t\"8\"\n"
        "\t\t\"labelText\"\t\"Decals\"\n"
        "\t\t\"textAlignment\"\t\"west\"\n"
        "\t}\n"
        "\t\"Sky3DCheck\"\n"
        "\t{\n"
        "\t\t\"ControlName\"\t\"CheckButton\"\n"
        "\t\t\"fieldName\"\t\"Sky3DCheck\"\n"
        "\t\t\"xpos\"\t\"262\"\n"
        "\t\t\"ypos\"\t\"86\"\n"
        "\t\t\"wide\"\t\"230\"\n"
        "\t\t\"tall\"\t\"24\"\n"
        "\t\t\"autoResize\"\t\"0\"\n"
        "\t\t\"pinCorner\"\t\"0\"\n"
        "\t\t\"visible\"\t\"1\"\n"
        "\t\t\"enabled\"\t\"1\"\n"
        "\t\t\"tabPosition\"\t\"9\"\n"
        "\t\t\"labelText\"\t\"3D skybox\"\n"
        "\t\t\"textAlignment\"\t\"west\"\n"
        "\t}\n"
        "\t\"GyroAimCheck\"\n"
        "\t{\n"
        "\t\t\"ControlName\"\t\"CheckButton\"\n"
        "\t\t\"fieldName\"\t\"GyroAimCheck\"\n"
        "\t\t\"xpos\"\t\"262\"\n"
        "\t\t\"ypos\"\t\"120\"\n"
        "\t\t\"wide\"\t\"230\"\n"
        "\t\t\"tall\"\t\"24\"\n"
        "\t\t\"autoResize\"\t\"0\"\n"
        "\t\t\"pinCorner\"\t\"0\"\n"
        "\t\t\"visible\"\t\"1\"\n"
        "\t\t\"enabled\"\t\"1\"\n"
        "\t\t\"tabPosition\"\t\"10\"\n"
        "\t\t\"labelText\"\t\"GamePad gyro aim\"\n"
        "\t\t\"textAlignment\"\t\"west\"\n"
        "\t}\n"
        "\t\"GyroInvertCheck\"\n"
        "\t{\n"
        "\t\t\"ControlName\"\t\"CheckButton\"\n"
        "\t\t\"fieldName\"\t\"GyroInvertCheck\"\n"
        "\t\t\"xpos\"\t\"262\"\n"
        "\t\t\"ypos\"\t\"154\"\n"
        "\t\t\"wide\"\t\"230\"\n"
        "\t\t\"tall\"\t\"24\"\n"
        "\t\t\"autoResize\"\t\"0\"\n"
        "\t\t\"pinCorner\"\t\"0\"\n"
        "\t\t\"visible\"\t\"1\"\n"
        "\t\t\"enabled\"\t\"1\"\n"
        "\t\t\"tabPosition\"\t\"11\"\n"
        "\t\t\"labelText\"\t\"Invert gyro up/down\"\n"
        "\t\t\"textAlignment\"\t\"west\"\n"
        "\t}\n"
        "\t\"GamePadPanelCheck\"\n"
        "\t{\n"
        "\t\t\"ControlName\"\t\"CheckButton\"\n"
        "\t\t\"fieldName\"\t\"GamePadPanelCheck\"\n"
        "\t\t\"xpos\"\t\"262\"\n"
        "\t\t\"ypos\"\t\"188\"\n"
        "\t\t\"wide\"\t\"230\"\n"
        "\t\t\"tall\"\t\"24\"\n"
        "\t\t\"autoResize\"\t\"0\"\n"
        "\t\t\"pinCorner\"\t\"0\"\n"
        "\t\t\"visible\"\t\"1\"\n"
        "\t\t\"enabled\"\t\"1\"\n"
        "\t\t\"tabPosition\"\t\"12\"\n"
        "\t\t\"labelText\"\t\"GamePad weapon panel\"\n"
        "\t\t\"textAlignment\"\t\"west\"\n"
        "\t}\n"
        "\t\"GamepadMenusCheck\"\n"
        "\t{\n"
        "\t\t\"ControlName\"\t\"CheckButton\"\n"
        "\t\t\"fieldName\"\t\"GamepadMenusCheck\"\n"
        "\t\t\"xpos\"\t\"262\"\n"
        "\t\t\"ypos\"\t\"222\"\n"
        "\t\t\"wide\"\t\"230\"\n"
        "\t\t\"tall\"\t\"24\"\n"
        "\t\t\"autoResize\"\t\"0\"\n"
        "\t\t\"pinCorner\"\t\"0\"\n"
        "\t\t\"visible\"\t\"1\"\n"
        "\t\t\"enabled\"\t\"1\"\n"
        "\t\t\"tabPosition\"\t\"13\"\n"
        "\t\t\"labelText\"\t\"Gamepad menus\"\n"
        "\t\t\"textAlignment\"\t\"west\"\n"
        "\t}\n"
        "}\n";

    void ProvisionPortResources( const char *pszModDir )
    {
        if ( !pszModDir || !pszModDir[0] )
            return;
        char szResDir[600], szOptionsRes[640];
        V_snprintf( szResDir, sizeof( szResDir ), "%s/resource", pszModDir );
        EnsureDir( szResDir );
        V_snprintf( szOptionsRes, sizeof( szOptionsRes ), "%s/OptionsSubWiiU.res", szResDir );
        WriteTaggedFileIfNeeded( szOptionsRes, "// HL2U-AUTO-RES", kOptionsSubWiiURes, false );
    }
}

#if defined( HL2U_GAME_PORTAL )
//-----------------------------------------------------------------------------
// Portal: the contents of Steam's "Portal" folder (portal/, hl2/, platform/),
// unmodified, in sd:/wiiu/portalu/ or in sd:/wiiu/portalu/Portal/.
//
// Everything written goes to sd:/wiiu/portalu/user/portal. The last component
// has to be "portal": COM_GetModDirectory() is the mod directory's base name,
// and the engine, gameui and the shader system compare it with "portal".
//
// The search paths are those of Steam's portal/gameinfo.txt, in its order,
// with the port's two differences (docs/ENGINE_BRINGUP.md section 9.12): the
// writable directory comes first, and platform/ is mounted as GAME, last.
//-----------------------------------------------------------------------------
static bool ResolvePortalLayout( const char *pszBase, char *pszBaseDir, size_t nBaseSize,
                                 char *pszModDir, size_t nModSize, bool *pbSteamLayout )
{
    char szProbe[640];
    V_snprintf( szProbe, sizeof( szProbe ), "%s/portal/portal_pak_dir.vpk", pszBase );
    const bool bDirect = FileExists( szProbe );
    V_snprintf( szProbe, sizeof( szProbe ), "%s/Portal/portal/portal_pak_dir.vpk", pszBase );
    const bool bNested = !bDirect && FileExists( szProbe );
    const char *pszRoot = bNested ? "../../Portal" : "../..";

    char szMod[560], szSub[640];
    V_snprintf( szSub, sizeof( szSub ), "%s/user", pszBase );
    EnsureDir( szSub );
    V_snprintf( szMod, sizeof( szMod ), "%s/user/portal", pszBase );
    EnsureDir( szMod );
    static const char *const kSubDirs[] = { "cfg", "save", "sound" };
    for ( int i = 0; i < (int)ARRAYSIZE( kSubDirs ); ++i )
    {
        V_snprintf( szSub, sizeof( szSub ), "%s/%s", szMod, kSubDirs[i] );
        EnsureDir( szSub );
    }

    static const struct { const char *pszID; const char *pszPath; } kPaths[] =
    {
        { "game+mod", "portal/portal_sound_vo_english.vpk" },
        { "game+mod", "portal/portal_pak.vpk" },
        { "game",     "hl2/hl2_textures.vpk" },
        { "game",     "hl2/hl2_sound_vo_english.vpk" },
        { "game",     "hl2/hl2_sound_misc.vpk" },
        { "game",     "hl2/hl2_misc.vpk" },
        { "game+mod", "portal" },
        { "game",     "hl2" },
        { "game",     "platform/platform_misc.vpk" },
        { "game",     "platform" },
    };

    char szGameInfo[2048];
    V_strncpy( szGameInfo,
        "// HL2U-AUTO-GAMEINFO\n"
        "\"GameInfo\"\n"
        "{\n"
        "\tgame\t\t\"Portal\"\n"
        "\ttitle\t\t\"Portal\"\n"
        "\ttype\t\tsingleplayer_only\n"
        "\tnodifficulty\t1\n"
        "\thasportals\t1\n"
        "\tFileSystem\n"
        "\t{\n"
        "\t\tSteamAppId\t\t400\n"
        "\t\tSearchPaths\n"
        "\t\t{\n"
        "\t\t\tgame+mod+mod_write+default_write_path\t|gameinfo_path|.\n"
        "\t\t\tgame_write\t|gameinfo_path|.\n",
        sizeof( szGameInfo ) );
    for ( int i = 0; i < (int)ARRAYSIZE( kPaths ); ++i )
    {
        char szLine[160];
        V_snprintf( szLine, sizeof( szLine ), "\t\t\t%s\t\"|gameinfo_path|%s/%s\"\n",
                    kPaths[i].pszID, pszRoot, kPaths[i].pszPath );
        V_strncat( szGameInfo, szLine, sizeof( szGameInfo ) );
    }
    V_strncat( szGameInfo, "\t\t}\n\t}\n}\n", sizeof( szGameInfo ) );

    V_snprintf( szSub, sizeof( szSub ), "%s/gameinfo.txt", szMod );
    WriteTaggedFileIfNeeded( szSub, "// HL2U-AUTO-GAMEINFO", szGameInfo, false );
    ProvisionPortResources( szMod );

    if ( pszBaseDir && nBaseSize > 0 )
        V_strncpy( pszBaseDir, pszBase, nBaseSize );
    if ( pszModDir && nModSize > 0 )
        V_strncpy( pszModDir, szMod, nModSize );
    if ( pbSteamLayout )
        *pbSteamLayout = true;
    return true;
}
#endif // HL2U_GAME_PORTAL

#if defined( HL2U_GAME_EP1 ) || defined( HL2U_GAME_EP2 )
//-----------------------------------------------------------------------------
// Episode One / Episode Two (CMake's HL2U_GAME).
//
// Steam keeps every Half-Life 2 game in one folder - hl2/, episodic/, ep2/,
// platform/ - and an episode mounts its own directory over the earlier games'
// (its gameinfo.txt). The card holds the same folders, untouched, beside each
// other; hl2/ may also be the older flat layout, where its files are directly
// in wiiu/hl2u.
//
// Everything the port writes goes to user/<mod>, so the games' saves and
// configurations stay apart. Its last component has to be Valve's name for
// the mod: COM_GetModDirectory() picks chapter titles by it.
//-----------------------------------------------------------------------------
namespace
{
#if defined( HL2U_GAME_EP2 )
    const char kEpisodeMod[]    = "ep2";
    const char kEpisodeTitle2[] = "== episode two ==";
    const int  kEpisodeAppId    = 420;
#else
    const char kEpisodeMod[]    = "episodic";
    const char kEpisodeTitle2[] = "== episode one ==";
    const int  kEpisodeAppId    = 380;
#endif

    class CGameInfoText
    {
    public:
        CGameInfoText() : m_nLen( 0 ) { m_szText[0] = '\0'; }

        void Add( const char *pszFormat, ... )
        {
            va_list args;
            va_start( args, pszFormat );
            const int n = V_vsnprintf( m_szText + m_nLen, (int)sizeof( m_szText ) - m_nLen,
                                       pszFormat, args );
            va_end( args );
            if ( n > 0 )
                m_nLen = MIN( m_nLen + n, (int)sizeof( m_szText ) - 1 );
        }

        // A VPK, if the card has it: which packs exist depends on the Steam
        // release (ep2_sound_vo_english is inside ep2_pak in some).
        void AddVpk( const char *pszPathIds, const char *pszRoot, const char *pszRel,
                     const char *pszDir, const char *pszVpk )
        {
            char szFile[640];
            V_snprintf( szFile, sizeof( szFile ), "%s/%s%s_dir.vpk", pszRoot, pszDir, pszVpk );
            if ( FileExists( szFile ) )
                Add( "\t\t\t%s\t\"|gameinfo_path|%s/%s%s.vpk\"\n", pszPathIds, pszRel, pszDir, pszVpk );
        }

        const char *Get() const { return m_szText; }

    private:
        char m_szText[4096];
        int  m_nLen;
    };
}

static void ResolveEpisodeLayout( const char *pszBase, char *pszMod, size_t nModSize )
{
    // Steam's folder contents in wiiu/hl2u, or the "Half-Life 2" folder itself.
    char szTest[640], szRoot[560];
    const char *pszRel = "../..";
    V_strncpy( szRoot, pszBase, sizeof( szRoot ) );
    V_snprintf( szTest, sizeof( szTest ), "%s/Half-Life 2/%s", pszBase, kEpisodeMod );
    if ( FileExists( szTest ) )
    {
        V_snprintf( szRoot, sizeof( szRoot ), "%s/Half-Life 2", pszBase );
        pszRel = "../../Half-Life 2";
    }

    // hl2/ as a folder, or flat.
    V_snprintf( szTest, sizeof( szTest ), "%s/hl2/hl2_misc_dir.vpk", szRoot );
    const char *pszHl2 = FileExists( szTest ) ? "hl2/" : "";

    // platform/ beside hl2/, or inside it.
    V_snprintf( szTest, sizeof( szTest ), "%s/platform", szRoot );
    const char *pszPlatform = FileExists( szTest ) ? "platform/" : "hl2/platform/";

    char szDir[640];
    V_snprintf( szDir, sizeof( szDir ), "%s/user", pszBase );
    EnsureDir( szDir );
    V_snprintf( pszMod, nModSize, "%s/user/%s", pszBase, kEpisodeMod );
    EnsureDir( pszMod );
    static const char *const kSubDirs[] = { "cfg", "save", "sound" };
    for ( int i = 0; i < ARRAYSIZE( kSubDirs ); ++i )
    {
        V_snprintf( szDir, sizeof( szDir ), "%s/%s", pszMod, kSubDirs[i] );
        EnsureDir( szDir );
    }

    // The order is that of Steam's ep2/gameinfo.txt: every VPK, newest game
    // first, then the loose directories, newest game first.
    CGameInfoText text;
    text.Add( "// HL2U-AUTO-GAMEINFO\n"
              "\"GameInfo\"\n{\n"
              "\tgame\t\t\"HALF-LIFE 2\"\n"
              "\ttitle\t\t\"HALF-LIFE'\"\n"
              "\ttitle2\t\t\"%s\"\n"
              "\ttype\t\tsingleplayer_only\n"
              "\tsupportsvr\t1\n\n"
              "\tFileSystem\n\t{\n"
              "\t\tSteamAppId\t\t%d\n"
              "\t\tSearchPaths\n\t\t{\n"
              "\t\t\tgame+mod+mod_write+default_write_path\t|gameinfo_path|.\n"
              "\t\t\tgame_write\t|gameinfo_path|.\n",
              kEpisodeTitle2, kEpisodeAppId );
#if defined( HL2U_GAME_EP2 )
    text.AddVpk( "game+mod", szRoot, pszRel, "ep2/", "ep2_sound_vo_english" );
    text.AddVpk( "game+mod", szRoot, pszRel, "ep2/", "ep2_pak" );
    const char *pszEp1Ids = "game";
#else
    const char *pszEp1Ids = "game+mod";
#endif
    text.AddVpk( pszEp1Ids, szRoot, pszRel, "episodic/", "ep1_sound_vo_english" );
    text.AddVpk( pszEp1Ids, szRoot, pszRel, "episodic/", "ep1_pak" );
    text.AddVpk( "game", szRoot, pszRel, pszHl2, "hl2_sound_vo_english" );
    text.AddVpk( "game", szRoot, pszRel, pszHl2, "hl2_pak" );
    text.AddVpk( "game", szRoot, pszRel, pszHl2, "hl2_textures" );
    text.AddVpk( "game", szRoot, pszRel, pszHl2, "hl2_sound_misc" );
    text.AddVpk( "game", szRoot, pszRel, pszHl2, "hl2_misc" );
    text.Add( "\t\t\tgame+mod\t\"|gameinfo_path|%s/%s\"\n", pszRel, kEpisodeMod );
#if defined( HL2U_GAME_EP2 )
    text.Add( "\t\t\tgame\t\"|gameinfo_path|%s/episodic\"\n", pszRel );
#endif
    text.Add( "\t\t\tgame\t\"|gameinfo_path|%s/%s\"\n", pszRel, pszHl2 );
    text.AddVpk( "game", szRoot, pszRel, pszPlatform, "platform_misc" );
    text.Add( "\t\t\tgame\t\"|gameinfo_path|%s/%s\"\n"
              "\t\t}\n\t}\n}\n", pszRel, pszPlatform );

    char szGameInfoPath[640];
    V_snprintf( szGameInfoPath, sizeof( szGameInfoPath ), "%s/gameinfo.txt", pszMod );
    WriteTaggedFileIfNeeded( szGameInfoPath, "// HL2U-AUTO-GAMEINFO", text.Get(), false );
    ProvisionPortResources( pszMod );
}
#endif // HL2U_GAME_EP1 || HL2U_GAME_EP2

bool HL2U_ResolveGameLayout( char *pszBaseDir, size_t nBaseSize,
                             char *pszModDir, size_t nModSize,
                             bool *pbSteamLayout )
{
    const char *pszMount = WHBGetSdCardMountPath();
    if ( !pszMount || !pszMount[0] )
        return false;

    char szBase[512];
    V_snprintf( szBase, sizeof( szBase ), "%s/" HL2U_SD_DIR, pszMount );
    EnsureDir( szBase );

#if defined( HL2U_GAME_PORTAL )
    return ResolvePortalLayout( szBase, pszBaseDir, nBaseSize, pszModDir, nModSize, pbSteamLayout );
#elif defined( HL2U_GAME_EP1 ) || defined( HL2U_GAME_EP2 )
    // What Steam's shortcut passes, and in the same bare form: the menus, the
    // AI node graph check and the achievements compare it with "ep2".
    if ( !CommandLine()->FindParm( "-game" ) )
        CommandLine()->AppendParm( "-game", kEpisodeMod );

    char szEpisodeMod[560];
    ResolveEpisodeLayout( szBase, szEpisodeMod, sizeof( szEpisodeMod ) );
    if ( pszBaseDir && nBaseSize > 0 )
        V_strncpy( pszBaseDir, szBase, nBaseSize );
    if ( pszModDir && nModSize > 0 )
        V_strncpy( pszModDir, szEpisodeMod, nModSize );
    if ( pbSteamLayout )
        *pbSteamLayout = true;
    return true;
#else
    // Support both:
    //   1) sd:/wiiu/hl2u/hl2 + sd:/wiiu/hl2u/platform (contents of Steam's "Half-Life 2" folder)
    //   2) sd:/wiiu/hl2u/Half-Life 2/hl2 + .../platform (the "Half-Life 2" folder itself copied in)
    char szMiscVpk[580], szPakVpk[580];
    V_snprintf( szMiscVpk, sizeof( szMiscVpk ), "%s/hl2/hl2_misc_dir.vpk", szBase );
    V_snprintf( szPakVpk, sizeof( szPakVpk ), "%s/hl2/hl2_pak_dir.vpk", szBase );
    const bool bDirectSteam = FileExists( szMiscVpk ) || FileExists( szPakVpk );

    char szNestedMisc[580], szNestedPak[580];
    V_snprintf( szNestedMisc, sizeof( szNestedMisc ), "%s/Half-Life 2/hl2/hl2_misc_dir.vpk", szBase );
    V_snprintf( szNestedPak, sizeof( szNestedPak ), "%s/Half-Life 2/hl2/hl2_pak_dir.vpk", szBase );
    const bool bNestedSteam = !bDirectSteam && ( FileExists( szNestedMisc ) || FileExists( szNestedPak ) );
    const bool bSteamLayout = bDirectSteam || bNestedSteam;

    char szMod[560];
    if ( bSteamLayout )
    {
        V_snprintf( szMod, sizeof( szMod ), "%s/user", szBase );
        EnsureDir( szMod );

        char szSub[600];
        V_snprintf( szSub, sizeof( szSub ), "%s/cfg", szMod );
        EnsureDir( szSub );
        V_snprintf( szSub, sizeof( szSub ), "%s/save", szMod );
        EnsureDir( szSub );
        V_snprintf( szSub, sizeof( szSub ), "%s/sound", szMod );
        EnsureDir( szSub );

        const char *pszHl2Rel = bNestedSteam ? "../Half-Life 2/hl2" : "../hl2";
        const char *pszPlatRel = "../platform";
        if ( bNestedSteam )
        {
            char szNestedRootPlat[580], szNestedSubPlat[580];
            V_snprintf( szNestedRootPlat, sizeof( szNestedRootPlat ), "%s/Half-Life 2/platform", szBase );
            V_snprintf( szNestedSubPlat, sizeof( szNestedSubPlat ), "%s/Half-Life 2/hl2/platform", szBase );
            pszPlatRel = ( !FileExists( szNestedRootPlat ) && FileExists( szNestedSubPlat ) )
                ? "../Half-Life 2/hl2/platform"
                : "../Half-Life 2/platform";
        }
        else
        {
            char szRootPlat[560], szNestedPlat[560];
            V_snprintf( szRootPlat, sizeof( szRootPlat ), "%s/platform", szBase );
            V_snprintf( szNestedPlat, sizeof( szNestedPlat ), "%s/hl2/platform", szBase );
            pszPlatRel = ( !FileExists( szRootPlat ) && FileExists( szNestedPlat ) )
                ? "../hl2/platform"
                : "../platform";
        }

        char szGameInfoPath[600];
        V_snprintf( szGameInfoPath, sizeof( szGameInfoPath ), "%s/gameinfo.txt", szMod );

        char szGameInfo[2048];
        V_snprintf( szGameInfo, sizeof( szGameInfo ),
            "// HL2U-AUTO-GAMEINFO\n"
            "\"GameInfo\"\n"
            "{\n"
            "\tgame\t\t\"HALF-LIFE 2\"\n"
            "\ttitle\t\t\"HALF-LIFE'\"\n"
            "\ttype\t\tsingleplayer_only\n"
            "\tsupportsvr\t1\n"
            "\n"
            "\tFileSystem\n"
            "\t{\n"
            "\t\tSteamAppId\t\t220\n"
            "\t\tSearchPaths\n"
            "\t\t{\n"
            "\t\t\tgame+mod+mod_write+default_write_path\t|gameinfo_path|.\n"
            "\t\t\tgame_write\t\t\t\t\t\t\t\t|gameinfo_path|.\n"
            "\t\t\tgame\t\t\t\t\t\t\t\t\t\"|gameinfo_path|%s/hl2_misc.vpk\"\n"
            "\t\t\tgame\t\t\t\t\t\t\t\t\t\"|gameinfo_path|%s/hl2_textures.vpk\"\n"
            "\t\t\tgame+mod\t\t\t\t\t\t\t\t\"|gameinfo_path|%s/hl2_pak.vpk\"\n"
            "\t\t\tgame\t\t\t\t\t\t\t\t\t\"|gameinfo_path|%s/hl2_sound_misc.vpk\"\n"
            "\t\t\tgame+mod\t\t\t\t\t\t\t\t\"|gameinfo_path|%s/hl2_sound_vo_english.vpk\"\n"
            "\t\t\tmod\t\t\t\t\t\t\t\t\t\t\"|gameinfo_path|%s\"\n"
            "\t\t\tgame\t\t\t\t\t\t\t\t\t\"|gameinfo_path|%s\"\n"
            "\t\t\tgame\t\t\t\t\t\t\t\t\t\"|gameinfo_path|%s/platform_misc.vpk\"\n"
            "\t\t\tgame\t\t\t\t\t\t\t\t\t\"|gameinfo_path|%s\"\n"
            "\t\t}\n"
            "\t}\n"
            "}\n",
            pszHl2Rel, pszHl2Rel, pszHl2Rel, pszHl2Rel, pszHl2Rel,
            pszHl2Rel, pszHl2Rel, pszPlatRel, pszPlatRel );
        WriteTaggedFileIfNeeded( szGameInfoPath, "// HL2U-AUTO-GAMEINFO", szGameInfo, false );
        ProvisionPortResources( szMod );
    }
    else
    {
        V_strncpy( szMod, szBase, sizeof( szMod ) );
        char szGameInfoPath[600];
        V_snprintf( szGameInfoPath, sizeof( szGameInfoPath ), "%s/gameinfo.txt", szMod );
        static const char kFlatGameInfo[] =
            "// HL2U-AUTO-GAMEINFO\n"
            "\"GameInfo\"\n"
            "{\n"
            "\tgame\t\t\"HALF-LIFE 2\"\n"
            "\ttitle\t\t\"HALF-LIFE'\"\n"
            "\ttype\t\tsingleplayer_only\n"
            "\tsupportsvr\t1\n"
            "\n"
            "\tFileSystem\n"
            "\t{\n"
            "\t\tSteamAppId\t\t220\n"
            "\t\tSearchPaths\n"
            "\t\t{\n"
            "\t\t\tgame\t\t\t\t\t\t\t\t\t|gameinfo_path|hl2_misc.vpk\n"
            "\t\t\tgame\t\t\t\t\t\t\t\t\t|gameinfo_path|hl2_textures.vpk\n"
            "\t\t\tgame+mod\t\t\t\t\t\t\t\t|gameinfo_path|hl2_pak.vpk\n"
            "\t\t\tgame\t\t\t\t\t\t\t\t\t|gameinfo_path|hl2_sound_misc.vpk\n"
            "\t\t\tgame+mod\t\t\t\t\t\t\t\t|gameinfo_path|hl2_sound_vo_english.vpk\n"
            "\t\t\tmod+mod_write+default_write_path\t|gameinfo_path|.\n"
            "\t\t\tgame+game_write\t\t\t\t\t\t\t|gameinfo_path|.\n"
            "\t\t\tgame\t\t\t\t\t\t\t\t\t|gameinfo_path|platform/platform_misc.vpk\n"
            "\t\t\tgame\t\t\t\t\t\t\t\t\t|gameinfo_path|platform\n"
            "\t\t}\n"
            "\t}\n"
            "}\n";
        WriteTaggedFileIfNeeded( szGameInfoPath, "// HL2U-AUTO-GAMEINFO", kFlatGameInfo, true );
        ProvisionPortResources( szMod );
    }

    if ( pszBaseDir && nBaseSize > 0 )
        V_strncpy( pszBaseDir, szBase, nBaseSize );
    if ( pszModDir && nModSize > 0 )
        V_strncpy( pszModDir, szMod, nModSize );
    if ( pbSteamLayout )
        *pbSteamLayout = bSteamLayout;
    return true;
#endif // HL2U_GAME_PORTAL, HL2U_GAME_EP1 || HL2U_GAME_EP2
}

//-----------------------------------------------------------------------------
// What both groups share: AddSystem over a list, logging what was added so
// the log records the list as built (it differs between the default and the
// full-engine image).
//
// AddSystem already names a failure ("AppFramework : Unable to create system
// %s!"); returning false from Create() then stops Startup() at CREATION.
//-----------------------------------------------------------------------------
class CHL2UAppSystemGroupBase : public CAppSystemGroup
{
    typedef CAppSystemGroup BaseClass;

public:
    explicit CHL2UAppSystemGroupBase( CAppSystemGroup *pParent ) : BaseClass( pParent ) {}

    virtual int  Main() OVERRIDE
    {
        Assert( !"CHL2U*AppSystemGroup::Main: driven by Startup(), not Run(); the frame loop is main.cpp's" );
        return 0;
    }
    virtual void PostShutdown() OVERRIDE {}
    virtual void Destroy() OVERRIDE {}

    // GetFactory() is protected and static; HL2U_AppSystemFactory() needs it.
    static CreateInterfaceFn Factory() { return GetFactory(); }

protected:
    bool AddSystemList( AppModule_t module, const char *const *ppNames, int nCount,
                        const char *pszGroupName )
    {
        char szList[512] = { 0 };
        for ( int i = 0; i < nCount; ++i )
        {
            if ( !AddSystem( module, ppNames[i] ) )
                return false;
            V_strncat( szList, i ? ", " : "", sizeof( szList ) );
            V_strncat( szList, ppNames[i], sizeof( szList ) );
        }
        Msg( "HL2U: app system group [%s]: %d system(s) added: %s\n",
             pszGroupName, nCount, szList );
        return true;
    }
};

//=============================================================================
// The base group: the port's CSteamApplication.
//=============================================================================
class CHL2UBaseAppSystemGroup : public CHL2UAppSystemGroupBase
{
public:
    CHL2UBaseAppSystemGroup() : CHL2UAppSystemGroupBase( NULL ) {}

    virtual bool Create() OVERRIDE;
    virtual bool PreInit() OVERRIDE;
};

//-----------------------------------------------------------------------------
// Stage 1 (CREATION). CSteamApplication::Create, minus Steam.
//
// The cvar system is first, as it is there, and has to be: every later
// system's Init registers ConVars (CTier1AppSystem::Init -> ConVar_Register),
// and CCvar::Connect is what installs the ConVar *query* interface that
// CCvar::RegisterConCommand consults when a second ConVar arrives under a
// name already taken. Upstream that is normal - each DLL had its own list,
// and shaderlib's BaseShader.cpp and cmaterialsystem.cpp both define
// mat_fullbright on purpose - but in one image both land in one list, so the
// linkage path runs for real, and with no query installed it dereferences
// NULL. CCvar::Connect falls back to a built-in default query when the
// factory has none (vstdlib/cvar.cpp), which is what the port wants: there is
// no engine to supply CVAR_QUERY_INTERFACE_VERSION.
//
// VStdLib_GetICVarFactory() is Sys_GetFactoryThis() on this platform, so both
// LoadModule calls return the same module; the two lines are kept so the list
// reads as Valve's.
//-----------------------------------------------------------------------------
bool CHL2UBaseAppSystemGroup::Create()
{
    AppModule_t cvarModule = LoadModule( VStdLib_GetICVarFactory() );
    AppModule_t self = LoadModule( Sys_GetFactoryThis() );
    if ( cvarModule == APP_MODULE_INVALID || self == APP_MODULE_INVALID )
        return false;

    static const char *const kCvar[] = { CVAR_INTERFACE_VERSION };
    static const char *const kFS[]   = { FILESYSTEM_INTERFACE_VERSION };
    return AddSystemList( cvarModule, kCvar, 1, "base: cvar" ) &&
           AddSystemList( self, kFS, 1, "base: filesystem" );
}

//-----------------------------------------------------------------------------
// Stage 3 (PREINITIALIZATION): after every Connect, before any Init. This is
// where the search paths go - CSourceAppSystemGroup::PreInit's
// FileSystem_MountContent is Valve's equivalent. Connect is what populates
// g_pFullFileSystem; Init is what first reads a file.
//
// The SD card must already be mounted (main() does it before Startup()):
// discovering here that the card is missing would be too late to skip the
// filesystem, and CafeOS has nothing else to mount.
//
// The search paths are Valve's FileSystem_LoadSearchPaths over the gameinfo.txt
// in the install root (assets/gameinfo/gameinfo.txt in the repo). It is the
// port's own, not Steam's: the card keeps hl2's files directly in wiiu/hl2u
// with platform/ inside it, where Steam's file expects hl2/ and platform/ side
// by side. docs/ENGINE_BRINGUP.md section 9.12 has the set and the two
// differences from the hand-written list this replaced.
//
// Two things the loader needs from the platform, both done here:
//   - a working directory in the install root. FileSystem_GetBaseDir builds
//     the base from argv[0] ("hl2u.rpx") made absolute against getcwd(), and
//     CGameUI::Start / FindPlatformDirectory build the platform and CONFIG
//     directories from getcwd() too. chdir() is accepted on the plain
//     "/vol/external01/..." spelling. getcwd() itself answers with a devoptab
//     prefix, "fs:/vol/...", which Source does not read as absolute; the
//     link wraps it (__wrap_getcwd, libc_compat_wiiu.cpp).
//   - FS_ERRORMODE_NONE: the default is to run vconfig and Error() on a
//     missing gameinfo.txt, neither of which exists here. The failure is
//     returned and PreInit fails the group with the loader's message.
//
// Host_Init reaches the same gameinfo.txt through CEngineAPI::SetStartupInfo ->
// COM_InitFilesystem (common.cpp:871), so the port and the engine agree on it.
//-----------------------------------------------------------------------------
bool CHL2UBaseAppSystemGroup::PreInit()
{
    IFileSystem *pFS = (IFileSystem *)FindSystem( FILESYSTEM_INTERFACE_VERSION );
    if ( !pFS )
        return false;

    char szBaseDir[512], szModDir[512];
    bool bSteamLayout = false;
    if ( !HL2U_ResolveGameLayout( szBaseDir, sizeof( szBaseDir ),
                                  szModDir, sizeof( szModDir ), &bSteamLayout ) )
    {
        Warning( "HL2U: PreInit needs an SD card mount path before search paths can be added\n" );
        return false;
    }

    if ( chdir( szBaseDir ) != 0 )
    {
        Warning( "HL2U: chdir(%s) failed (errno %d)\n", szBaseDir, errno );
        return false;
    }

    Msg( "HL2U: layout: %s (base='%s', mod='%s')\n",
         bSteamLayout ? "steam-dropin" : "flat", szBaseDir, szModDir );

    FileSystem_SetErrorMode( FS_ERRORMODE_NONE );

    CFSSearchPathsInit initInfo;
    initInfo.m_pDirectoryName = szModDir;
    initInfo.m_pFileSystem = pFS;
    initInfo.m_pLanguage = "english";
    initInfo.m_bLowViolence = false;

    FSReturnCode_t ret = FileSystem_LoadSearchPaths( initInfo );
    if ( ret != FS_OK )
    {
        Warning( "HL2U: FileSystem_LoadSearchPaths(%s) failed: %s\n", szModDir,
                 FileSystem_GetLastErrorString() );
        return false;
    }
    Msg( "HL2U: FileSystem_LoadSearchPaths ok, modpath='%s'\n", initInfo.m_ModPath );

    // The set as built, in search order.
    pFS->PrintSearchPaths();
    return true;
}

//=============================================================================
// The main group: the port's CSourceAppSystemGroup.
//=============================================================================
class CHL2UAppSystemGroup : public CHL2UAppSystemGroupBase
{
public:
    explicit CHL2UAppSystemGroup( CAppSystemGroup *pParent ) : CHL2UAppSystemGroupBase( pParent ) {}

    virtual bool Create() OVERRIDE;

    // Nothing to do between Connect and Init. CSourceAppSystemGroup::PreInit
    // calls ConnectTier1/2/3Libraries here; in this image the systems'
    // own CTier{1,2,3}AppSystem::Connect already did, with this group's
    // factory, and the Steam mounting that follows has no meaning here.
    virtual bool PreInit() OVERRIDE { return true; }
};

//-----------------------------------------------------------------------------
// Stage 1 (CREATION): the launcher's list (launcher.cpp:668), minus:
//
//   - "engine" / CVAR_QUERY_INTERFACE_VERSION (the launcher's first entry):
//     nothing in this image registers it, and CCvar::Connect's default query
//     is what the port relies on (see the base group). It comes back, first,
//     when nilusr_engine is on hl2u's link line.
//   - video_services: no target compiles it; nothing here plays Bink.
//   - "engine" / VENGINE_LAUNCHER_API_VERSION: CEngineAPI, not linked yet.
//   - QUEUEDLOADER_INTERFACE_VERSION, sourcevr, p4lib: not needed here.
//   - FILESYSTEM_INTERFACE_VERSION is not missing: like the launcher's list,
//     this one leaves it to the parent (the base group).
//
// The engine-module entries (datacache's three interfaces, studiorender,
// vphysics) are compiled in when their module objects are on hl2u's link
// line, which CMake says with HL2U_LINKS_ENGINE_MODULES - in every
// configuration since section 9.8 (task 2b). They are Connected and Init'd
// here, and src/world/mdl_load.cpp loads every model through g_pMDLCache
// afterwards. CMDLCache::Connect fails unless studiorender and vphysics are
// connected too, which is why all five come together.
//
// MAT_SYSTEM_SURFACE_INTERFACE_VERSION is NOT in this list, and must not be:
// AddSystem resolves through the module factory, which does not know that
// name. It resolves through FindSystem's QueryInterface fallback, which is the
// point.
//
// Order is Connect/Init order, and its reverse is Shutdown/Disconnect order.
//-----------------------------------------------------------------------------
bool CHL2UAppSystemGroup::Create()
{
    AppModule_t self = LoadModule( Sys_GetFactoryThis() );
    if ( self == APP_MODULE_INVALID )
        return false;

    static const char *const kSystems[] =
    {
        INPUTSYSTEM_INTERFACE_VERSION,         // hl2u_platform/inputsystem_wiiu.cpp
        MATERIAL_SYSTEM_INTERFACE_VERSION,     // nilusr_materialsystem
#if defined( HL2U_LINKS_ENGINE_MODULES )
        DATACACHE_INTERFACE_VERSION,           // nilusr_datacache_module.o
        MDLCACHE_INTERFACE_VERSION,            // nilusr_datacache_module.o
        STUDIO_DATA_CACHE_INTERFACE_VERSION,   // nilusr_datacache_module.o
        STUDIO_RENDER_INTERFACE_VERSION,       // nilusr_studiorender_module.o
        VPHYSICS_INTERFACE_VERSION,            // nilusr_vphysics_module.o
#endif
        // Before vgui2, so it replaces vgui2's own surface - Valve's comment,
        // and load-bearing here too: vgui2 keeps a private g_pSurface that
        // only CVGui::Connect populates (docs/PORTING_NOTES.md).
        VGUI_SURFACE_INTERFACE_VERSION,        // nilusr_vguimatsurface
        VGUI_IVGUI_INTERFACE_VERSION,          // nilusr_vgui2
    };

    if ( !AddSystemList( self, kSystems, ARRAYSIZE( kSystems ), "main" ) )
        return false;

    IMaterialSystem *pMaterials =
        (IMaterialSystem *)FindSystem( MATERIAL_SYSTEM_INTERFACE_VERSION );
    if ( !pMaterials )
        return false;

    // Before Connect, which is where CMaterialSystem::Connect reads the shader
    // API's interfaces from the factory this sets up. Not a file to load:
    // Sys_LoadModule is static here, so this only picks which
    // already-registered IShaderAPI the material system asks for.
    pMaterials->SetShaderAPI( "shaderapiwiiu" );
    return true;
}

//-----------------------------------------------------------------------------
// Construct-on-first-use, not file-scope objects: CAppSystemGroup's
// constructor allocates (m_SystemDict is a CUtlDict), and docs/PORTING_NOTES.md's
// init_priority note makes construction order link order, with Source's
// allocator not first. Same treatment KeyValuesSystem() and FontManager()
// needed.
//-----------------------------------------------------------------------------
CAppSystemGroup *HL2U_BaseAppSystemGroup()
{
    static CHL2UBaseAppSystemGroup s_Group;
    return &s_Group;
}

CAppSystemGroup *HL2U_AppSystemGroup()
{
    static CHL2UAppSystemGroup s_Group( HL2U_BaseAppSystemGroup() );
    return &s_Group;
}

//-----------------------------------------------------------------------------
// AppSystemCreateInterfaceFn. It resolves against s_pCurrentAppSystem, which
// each group's Startup()/Shutdown() sets to itself - so it is only valid once
// the base group has started, and it dereferences NULL before that
// (AppSystemGroup.cpp:347, unguarded).
//-----------------------------------------------------------------------------
CreateInterfaceFn HL2U_AppSystemFactory()
{
    return CHL2UAppSystemGroupBase::Factory();
}
