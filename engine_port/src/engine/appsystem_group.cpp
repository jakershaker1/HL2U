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
#include <whb/sdcard.h>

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
// These hand-written AddSearchPath calls stay for now, rather than
// FileSystem_LoadSearchPaths() reading the gameinfo.txt on the card. That was
// measured (docs/ENGINE_BRINGUP.md section 9.10). Run here, Valve's loader
// mounts no VPK at all, for two reasons:
//   - its base directory comes from argv[0] and getcwd(), which are
//     "hl2u.rpx" and "fs:/vol/external01". The devoptab prefix makes every
//     derived path relative, so it nests: "fs:/vol/external01/fs:/vol/...".
//   - the card's gameinfo.txt is Steam's. It names "hl2/hl2_pak.vpk" and
//     "platform/" under an install root, but this card keeps hl2's files
//     directly in wiiu/hl2u, with platform/ inside that directory.
// Host_Init reaches gameinfo.txt through CEngineAPI::SetStartupInfo ->
// COM_InitFilesystem (common.cpp:871), so the two will have to agree before
// task 9. Section 9.10 lists every difference between this list and what
// gameinfo.txt asks for, and what it would take to close them.
//-----------------------------------------------------------------------------
bool CHL2UBaseAppSystemGroup::PreInit()
{
    IFileSystem *pFS = (IFileSystem *)FindSystem( FILESYSTEM_INTERFACE_VERSION );
    if ( !pFS )
        return false;

    const char *pszMount = WHBGetSdCardMountPath();
    if ( !pszMount || !pszMount[0] )
    {
        Warning( "HL2U: PreInit needs an SD card mount path before search paths can be added\n" );
        return false;
    }

    char szGameDir[512];
    V_snprintf( szGameDir, sizeof( szGameDir ), "%s/wiiu/hl2u", pszMount );
    pFS->AddSearchPath( szGameDir, "GAME" );
    pFS->AddSearchPath( szGameDir, "MOD" );
    pFS->AddSearchPath( szGameDir, "EXECUTABLE_PATH" );
    Msg( "HL2U: filesystem search path -> %s\n", szGameDir );

    // The VPKs.
    //
    // Loose files are already searched (the directory above), and they take
    // priority because they were added first - which matches how a Source
    // install behaves and means a file dropped on the SD card overrides the
    // packed one.
    //
    // AddSearchPath recognises a .vpk path and routes it to AddVPKFile;
    // CPackedStore then strips "_dir" and reopens the set, picking up the
    // numbered parts alongside it. So the directory file is the right thing to
    // name here, not the basename.
    //
    // The sound VPKs are mounted because mounting reads only the directory
    // file (113 KiB and 97 KiB, a sixth of hl2_misc's); the archives are read
    // one sound at a time, on demand.
    //
    // The VPK directory is byte-swapped in place on load (README endianness
    // notes); if that goes wrong, it goes wrong here.
    static const char *const kVPKNames[] =
    {
        "hl2_misc",              // resource/, materials/vgui, models, scripts
        "hl2_textures",          // the bulk of the world and model textures
        "hl2_pak",               // maps' embedded content
        "hl2_sound_misc",        // UI, weapons, ambients, physics - and music
        "hl2_sound_vo_english",  // speech
    };

    for ( size_t i = 0; i < ARRAYSIZE( kVPKNames ); ++i )
    {
        char szVPK[512];
        V_snprintf( szVPK, sizeof( szVPK ), "%s/%s_dir.vpk", szGameDir, kVPKNames[i] );

        // Checked rather than assumed: AddSearchPath on a missing VPK is
        // silent, and a missing pack would otherwise show up much later as
        // materials that will not resolve.
        if ( !pFS->FileExists( szVPK ) )
        {
            Warning( "HL2U: VPK not found, skipping: %s\n", szVPK );
            continue;
        }

        pFS->AddSearchPath( szVPK, "GAME", PATH_ADD_TO_TAIL );
        Msg( "HL2U: mounted %s_dir.vpk\n", kVPKNames[i] );
    }

    // The platform tree, searched under the same "GAME" path ID.
    //
    // A Source install is two trees: the mod's own and the shared platform/,
    // both game search paths in gameinfo.txt. The UI is what needs the second:
    // hl2/resource/SourceScheme.res is a single `#base "SourceSchemeBase.res"`
    // line, and that file lives in platform/resource/. Without this path the
    // scheme still "loads" - KeyValues treats a missing #base as a warning -
    // with no fonts, colours or borders in it.
    {
        char szPlatformDir[512];
        V_snprintf( szPlatformDir, sizeof( szPlatformDir ), "%s/platform", szGameDir );

        if ( pFS->IsDirectory( szPlatformDir ) )
        {
            pFS->AddSearchPath( szPlatformDir, "GAME", PATH_ADD_TO_TAIL );
            Msg( "HL2U: platform search path -> %s\n", szPlatformDir );

            char szPlatformVPK[512];
            V_snprintf( szPlatformVPK, sizeof( szPlatformVPK ),
                        "%s/platform_misc_dir.vpk", szPlatformDir );
            if ( pFS->FileExists( szPlatformVPK ) )
            {
                pFS->AddSearchPath( szPlatformVPK, "GAME", PATH_ADD_TO_TAIL );
                Msg( "HL2U: mounted platform_misc_dir.vpk\n" );
            }
        }
        else
        {
            Warning( "HL2U: no platform/ directory at %s - the UI scheme will "
                     "load empty (see the #base note above)\n", szPlatformDir );
        }
    }


    // The set as built, in search order. This is the "before" that a switch to
    // FileSystem_LoadSearchPaths has to reproduce (section 9.4 task 5).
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
        // only CVGui::Connect populates (README).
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
// constructor allocates (m_SystemDict is a CUtlDict), and the README's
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
