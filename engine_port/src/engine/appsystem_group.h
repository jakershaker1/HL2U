//=============================================================================
// appsystem_group.h - the port's two CAppSystemGroups (appsystem_group.cpp).
//
// Both are constructed on first use and driven by Startup()/Shutdown() from
// main(), which keeps its own frame loop. The base group (cvar, filesystem) is
// the parent of the main group; start the base group first, shut it down last.
//=============================================================================
#ifndef HL2U_APPSYSTEM_GROUP_H
#define HL2U_APPSYSTEM_GROUP_H

#include "tier1/interface.h"   // CreateInterfaceFn

class CAppSystemGroup;

// cvar + filesystem, with the search paths in its PreInit. The port's
// CSteamApplication.
CAppSystemGroup *HL2U_BaseAppSystemGroup();

// Everything else main() stands up, parented to the base group. The port's
// CSourceAppSystemGroup, and what CEngineAPI::SetStartupInfo will be handed as
// StartupInfo_t::m_pParentAppSystemGroup.
CAppSystemGroup *HL2U_AppSystemGroup();

// The groups' factory - the port's g_AppSystemFactory. FindSystem on the most
// recently started group: its dictionary, then every system's
// QueryInterface, then the parent. Valid only after the base group's
// Startup() has been called.
CreateInterfaceFn HL2U_AppSystemFactory();

#endif // HL2U_APPSYSTEM_GROUP_H
