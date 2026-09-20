//=============================================================================
// appsystem_group.cpp - the CAppSystemGroup docs/ENGINE_BRINGUP.md section 9
// decided on, as a skeleton.
//
// NOT ON THE BOOT PATH. Nothing links this file: it is built only when
// HL2U_APPSYSTEM_GROUP_SKELETON=ON, into an object library with no consumer,
// so that the next round starts from something that compiles rather than from
// a description. engine_port/src/main.cpp is unchanged and still stands every
// system up by hand.
//
// WHY THIS SHAPE (the short version; section 9 has the measurements)
//
//   The port does not need a second startup sequence. It needs the one it
//   already has to be *describable* to Valve's code, because three things the
//   engine asks for are properties of CAppSystemGroup rather than of the
//   systems themselves:
//
//     1. A factory with a QueryInterface fallback. CAppSystemGroup::GetFactory
//        returns AppSystemCreateInterfaceFn -> FindSystem, which, when a name
//        is not in its dictionary, asks every registered system
//        QueryInterface( pName ). tier1's CreateInterface does a strcmp against
//        the InterfaceReg list and nothing else. That difference is not
//        academic: vguimatsurface registers exactly one version string
//        (VGUI_SURFACE_INTERFACE_VERSION, MatSystemSurface.cpp:146) and answers
//        MAT_SYSTEM_SURFACE_INTERFACE_VERSION only from its own
//        QueryInterface override (MatSystemSurface.cpp:291). So
//        ConnectTier3Libraries, handed Sys_GetFactoryThis(), leaves
//        g_pMatSystemSurface NULL - which is what it is in hl2u today - and
//        CEngineAPI::Connect (sys_dll2.cpp:1018) hard-fails on exactly that
//        pointer.
//
//     2. A parent group. CEngineAPI::RunListenServer builds a
//        CModAppSystemGroup whose parent is m_StartupInfo.m_pParentAppSystemGroup,
//        and CAppSystemGroup::FindSystem walks to that parent when its own
//        systems do not answer. Without a parent group, the mod group resolves
//        nothing the engine did not itself register.
//
//     3. An ordered Connect/Init/Shutdown/Disconnect with named failures.
//        The port already performs the Connect-then-Init half by hand for
//        cvar, filesystem, materialsystem, vgui2 and vguimatsurface (this is
//        real IAppSystem protocol - CTier1AppSystem::Connect calls
//        ConnectTier1Libraries, CTier2AppSystem::Connect calls
//        ConnectTier2Libraries, CTier1AppSystem::Init calls ConVar_Register).
//        What it does not have is the list, the reverse-order teardown, or
//        ReportStartupFailure naming the stage and the system.
//
//   So: adopt the group, keep the sequence. main.cpp stays the outer shell and
//   keeps its frame loop; this group is driven by Startup()/Shutdown(), the
//   pair Valve documents as "use this version in cases where you can't control
//   the main loop and expect to be ticked" (IAppSystemGroup.h), not by Run().
//
// WHAT IS DELIBERATELY NOT ADOPTED
//
//   CSourceAppSystemGroup (launcher/launcher.cpp, which no target compiles) and
//   CEngineAPI::OnStartup. OnStartup's four steps are game->Init,
//   videomode->Init, InitRegistry and materials->ModInit +
//   InitMaterialSystemConfig; the port has measured replacements for the first
//   two (sys_stubwind.cpp's no-window CGame and sys_getmodes.cpp's __WIIU__
//   branch, both already compiled), no registry, and a documented reason to
//   skip the fourth (main.cpp:1179, "it crashed six different ways in a row").
//   Section 9's task list re-opens that fourth one on its own terms.
//
// HOW TO FINISH THIS FILE
//
//   Every method below says what belongs in it. The order of AddSystem calls
//   in Create() is the launcher's own order (launcher.cpp:668), minus the
//   entries that have no meaning here, and it matters: ConnectSystems() and
//   InitSystems() walk this list front to back, and ShutdownSystems() /
//   DisconnectSystems() walk it back to front.
//=============================================================================

#include "appframework/IAppSystemGroup.h"
#include "appframework/IAppSystem.h"
#include "interface.h"
#include "tier0/dbg.h"

#include "icvar.h"
#include "filesystem.h"
#include "inputsystem/iinputsystem.h"
#include "materialsystem/imaterialsystem.h"
#include "datacache/idatacache.h"
#include "datacache/imdlcache.h"
#include "istudiorender.h"
#include "vphysics_interface.h"
#include "vgui/ISurface.h"
#include "vgui/IVGui.h"

//-----------------------------------------------------------------------------
// The port's group.
//
// One module: this image. Sys_LoadModule returns SYS_STATIC_SELF_MODULE on
// this platform (tier1/interface.cpp:319) and Sys_GetFactory maps it back to
// Sys_GetFactoryThis(), so LoadModule( CreateInterfaceFn ) - the overload
// CSteamApplication::Create uses for the cvar factory - is the honest way to
// say "everything is here already" without pretending to load a file.
//-----------------------------------------------------------------------------
class CHL2UAppSystemGroup : public CAppSystemGroup
{
    typedef CAppSystemGroup BaseClass;

public:
    CHL2UAppSystemGroup() : BaseClass( NULL ) {}

    // IAppSystemGroup
    virtual bool Create() OVERRIDE;
    virtual bool PreInit() OVERRIDE;
    virtual int  Main() OVERRIDE;
    virtual void PostShutdown() OVERRIDE;
    virtual void Destroy() OVERRIDE;
};

//-----------------------------------------------------------------------------
// Stage 1 (CREATION): build the ordered list.
//
// This is the launcher's list (launcher.cpp:668) with four differences, each
// of which is a measurement rather than a preference:
//
//   - "engine" / CVAR_QUERY_INTERFACE_VERSION is dropped for now. The launcher
//     puts it first so the engine's ConVar query beats vstdlib's default;
//     CCvar::Connect already falls back to a built-in query when the factory
//     has none, which is what the port relies on today (README, "The cvar
//     system has to be Connect()ed explicitly"). It comes back the moment
//     nilusr_engine is on hl2u's link line, and it must stay first.
//   - video_services is dropped: no target compiles it and nothing on this
//     console plays Bink.
//   - The four entries below datacache (studiorender, vphysics, the two
//     datacache interfaces) are the delta between hl2u's link line today
//     (HL2U_WHOLE_ARCHIVE_LIBS) and this list. All four register for real -
//     datacache.cpp:35, mdlcache.cpp:563-564, studiorendercontext.cpp:56,
//     vphysics/main.cpp:127 - they are simply not linked into hl2u yet.
//   - MAT_SYSTEM_SURFACE_INTERFACE_VERSION is NOT in this list, and must not
//     be: AddSystem() resolves through the raw factory, which does not know
//     that name. It resolves later, through this group's own FindSystem
//     fallback, which is the whole point (see the header comment).
//
// AddSystem returning NULL is a real failure and must return false: the group
// then reports CREATION as the error stage and nothing further runs.
//-----------------------------------------------------------------------------
bool CHL2UAppSystemGroup::Create()
{
    // TODO(section 9, task 2): uncomment, in this order.
    //
    // AppModule_t self = LoadModule( Sys_GetFactoryThis() );
    //
    // static const char *const pSystems[] =
    // {
    //     INPUTSYSTEM_INTERFACE_VERSION,        // hl2u_platform/inputsystem_wiiu.cpp
    //     FILESYSTEM_INTERFACE_VERSION,         // nilusr_filesystem
    //     MATERIAL_SYSTEM_INTERFACE_VERSION,    // nilusr_materialsystem
    //     DATACACHE_INTERFACE_VERSION,          // nilusr_datacache  (not linked yet)
    //     MDLCACHE_INTERFACE_VERSION,           // nilusr_datacache  (not linked yet)
    //     STUDIO_DATA_CACHE_INTERFACE_VERSION,  // nilusr_datacache  (not linked yet)
    //     STUDIO_RENDER_INTERFACE_VERSION,      // nilusr_studiorender (not linked yet)
    //     VPHYSICS_INTERFACE_VERSION,           // nilusr_vphysics   (not linked yet)
    //     // Before vgui2, so it replaces vgui2's own surface. Valve's comment,
    //     // and it is load-bearing here too: vgui2 keeps a private g_pSurface
    //     // that only CVGui::Connect populates (README).
    //     VGUI_SURFACE_INTERFACE_VERSION,       // nilusr_vguimatsurface
    //     VGUI_IVGUI_INTERFACE_VERSION,         // nilusr_vgui2
    // };
    //
    // for ( int i = 0; i < ARRAYSIZE( pSystems ); ++i )
    // {
    //     if ( !AddSystem( self, pSystems[i] ) )
    //         return false;
    // }
    //
    // IMaterialSystem *pMaterials =
    //     (IMaterialSystem *)FindSystem( MATERIAL_SYSTEM_INTERFACE_VERSION );
    // if ( !pMaterials )
    //     return false;
    //
    // // Not a file to load: Sys_LoadModule is static here, so this only picks
    // // which already-registered IShaderAPI the material system asks for.
    // // Same string main.cpp passes to IMaterialSystem::Init today.
    // pMaterials->SetShaderAPI( "shaderapiwiiu" );

    Warning( "HL2U: CHL2UAppSystemGroup::Create is a skeleton - nothing added\n" );
    return false;
}

//-----------------------------------------------------------------------------
// Stage 3 (PREINITIALIZATION): runs after every system's Connect, before any
// system's Init. This is where the search paths go.
//
// That placement is the launcher's (CSourceAppSystemGroup::PreInit) and it is
// not arbitrary: Connect is what populates g_pFullFileSystem, and Init is what
// first reads a file - CBaseFileSystem::Init() -> ConVar_Register(), and every
// later Init that loads a config. Mounting between the two is the only window.
//
// What belongs here is exactly what BringUpFileSystem does today from
// "AddSearchPath(szGameDir, GAME)" onward (main.cpp:947-1030): the three path
// IDs, the five VPKs, and the platform/ tree with its own VPK. What does NOT
// belong here is WHBMountSdCard() - that has to have happened before Create(),
// because AddSystem() on the filesystem is already too late to discover the
// card is missing.
//
// The open question this stage inherits, and section 9 task 5 owns: whether
// those hand-written AddSearchPath calls stay, or become
// FileSystem_LoadSearchPaths() reading the gameinfo.txt that is already on the
// card. Host_Init's own path reaches gameinfo.txt through
// CEngineAPI::SetStartupInfo -> COM_InitFilesystem (common.cpp:871), so the
// two will have to agree eventually; nothing has parsed it here yet.
//-----------------------------------------------------------------------------
bool CHL2UAppSystemGroup::PreInit()
{
    // TODO(section 9, task 5): the search-path block from main.cpp.
    return true;
}

//-----------------------------------------------------------------------------
// Stage 5: the application's own main loop.
//
// Deliberately empty and deliberately never called. main.cpp keeps
// while (wiiu::isRunning()), and this group is driven by Startup()/Shutdown()
// around it rather than by Run(), so Main() is unreachable by construction.
// It exists because IAppSystemGroup declares it pure virtual.
//
// If a later round does move the loop in here, it becomes the port's
// equivalent of CModAppSystemGroup::Main() - eng->Load( false, basedir ),
// which is Sys_InitGame -> Host_Init, then the frame pump. Section 9's task
// list ends one step short of that on purpose.
//-----------------------------------------------------------------------------
int CHL2UAppSystemGroup::Main()
{
    Assert( !"CHL2UAppSystemGroup::Main: the frame loop lives in main.cpp" );
    return 0;
}

//-----------------------------------------------------------------------------
// Stage 6 (POSTSHUTDOWN) and stage 8 (DESTRUCTION).
//
// ShutdownSystems() has already run in reverse order by the time PostShutdown
// is called, and DisconnectSystems() runs after it. main.cpp's current
// teardown - gx2::DebugDrawShutdown, pFileSystem->Shutdown, snd::Shutdown,
// wiiu::shutdown - is in forward order and shuts down exactly one of the
// systems the group would own, so moving it here is not a copy: the
// filesystem's Shutdown stops being main.cpp's job and the rest stays.
//-----------------------------------------------------------------------------
void CHL2UAppSystemGroup::PostShutdown()
{
}

void CHL2UAppSystemGroup::Destroy()
{
}

//-----------------------------------------------------------------------------
// The one symbol anything outside this file would reference.
//
// Returns the group's factory once Startup() has succeeded, which is what
// StartupInfo_t::m_pParentAppSystemGroup and g_AppSystemFactory both want. A
// file-scope static rather than a global object: the README's init_priority
// note (devkitPPC walks .ctors backward, so CONSTRUCT_EARLY is defined empty
// and construction order is link order) makes any new file-scope object with a
// non-trivial constructor a hazard, and CAppSystemGroup's constructor
// allocates - m_SystemDict is a CUtlDict. Construct-on-first-use, the same
// treatment KeyValuesSystem() and FontManager() already needed.
//-----------------------------------------------------------------------------
CAppSystemGroup *HL2U_AppSystemGroup()
{
    static CHL2UAppSystemGroup s_Group;
    return &s_Group;
}
