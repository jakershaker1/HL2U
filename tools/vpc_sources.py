#!/usr/bin/env python3
"""Emit a CMake source list from a Nilusr VPC project pair."""

import argparse
import os
import sys


# Per-project VPC entry points and the feature defines the parser evaluates
# its [$TAG] conditionals against.
#
# Deliberately no WIN32/POSIX/X360/OSXALL/LINUXALL/TF/BUILD_REPLAY platform
# tags: bare-tag conditionals ([$WIN32]) then resolve false and drop out,
# negated ones ([!$X360]) resolve true and stay. This is what already makes
# basepresence.cpp [$WIN32||$POSIX] fall out of the server list.
PROJECTS = {
    "game/server": {
        "files": ["server_base.vpc", "server_hl2.vpc"],
        "defines": [
            "GAME_DLL",
            "HL2_DLL",
            "SWDS",
            "USES_SAVERESTORE",
            "DISABLE_STEAM",
            "NO_STEAM",
            "VERSION_SAFE_STEAM_API_INTERFACES",
        ],
    },
    # HL2U: HL2U_GAME=portal. As the hl2 pair, with server_portal.vpc /
    # client_portal.vpc's own $PreprocessorDefinitions.
    "game/server:portal": {
        "files": ["server_base.vpc", "server_portal.vpc"],
        "defines": [
            "GAME_DLL",
            "PORTAL",
            "HL2_DLL",
            "HL2_EPISODIC",
            "SWDS",
            "USES_SAVERESTORE",
            "DISABLE_STEAM",
            "NO_STEAM",
            "VERSION_SAFE_STEAM_API_INTERFACES",
        ],
    },
    "game/client:portal": {
        "files": ["client_base.vpc", "client_portal.vpc"],
        "defines": [
            "POSIX",  # see game/client below
            "CLIENT_DLL",
            "PORTAL",
            "HL2_CLIENT_DLL",
            "HL2_EPISODIC",
            "VECTOR",
            "NO_STRING_T",
            "PROTECTED_THINGS_ENABLE",
            "DISABLE_STEAM",
            "NO_STEAM",
            "VERSION_SAFE_STEAM_API_INTERFACES",
        ],
    },
    "game/client": {
        "files": ["client_base.vpc", "client_hl2.vpc"],
        "defines": [
            # The one platform tag this file's header note says is
            # deliberately absent, added back for this project only, and
            # measured: with POSIX defined the resolved list grows by exactly
            # one file and loses none - game/client/basepresence.cpp, which
            # client_base.vpc:422 gates [$WIN32||$POSIX]. That file is the only
            # definition of `IPresence *presence`, which
            # game/client/cdll_client_int.cpp dereferences in five places
            # through game/client/ipresence.h's `extern` with no #if around
            # it, so dropping it is not an option the source offers. This
            # build really is POSIX (engine_port/CMakeLists.txt's
            # nilusr_build_settings defines POSIX=1/_POSIX=1), so the tag is
            # true here in the same sense it is true for the compiler.
            "POSIX",
            "CLIENT_DLL",
            "HL2_CLIENT_DLL",
            "VECTOR",
            "NO_STRING_T",
            "PROTECTED_THINGS_ENABLE",
            "DISABLE_STEAM",
            "NO_STEAM",
            "VERSION_SAFE_STEAM_API_INTERFACES",
        ],
    },
}


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--nilusr", required=True)
    parser.add_argument("--project", required=True)
    parser.add_argument("--game", default="hl2", choices=["hl2", "portal"])
    parser.add_argument("--output-variable", required=True)
    # Paths (relative to the project dir, forward slashes) to drop from the
    # emitted list. The caller supplies a reason in its own comment.
    parser.add_argument("--exclude", action="append", default=[])
    args = parser.parse_args()

    key = args.project if args.game == "hl2" else "{}:{}".format(
        args.project, args.game)
    if key not in PROJECTS:
        sys.stderr.write(
            "unknown project {!r}; known: {}\n".format(
                args.project, ", ".join(sorted(PROJECTS))))
        return 2

    project = PROJECTS[key]
    nilusr = os.path.abspath(args.nilusr)
    project_dir = os.path.join(nilusr, args.project)
    parser_dir = os.path.join(nilusr, "scripts", "waifulib")
    sys.path.insert(0, parser_dir)

    import vpc_parser

    class Environment:
        pass

    environment = Environment()
    environment.SUBPROJECT_PATH = [project_dir]
    environment.DEFINES = list(project["defines"])

    result = vpc_parser.parse_vpcs(environment, project["files"], "../..")

    # VPC spells the same file three ways ("./mumble.cpp", "replay/x.cpp",
    # "../../game/shared/y.cpp"), so match an exclusion against the resolved
    # absolute path's tail rather than against the raw string.
    excluded = ["/" + e.replace("\\", "/").lstrip("./") for e in args.exclude]
    unused = set(excluded)
    seen = set()
    print("set({}".format(args.output_variable))
    for source in result["sources"]:
        path = os.path.normpath(os.path.join(project_dir, source)).replace("\\", "/")
        hit = [e for e in excluded if path.endswith(e)]
        if hit:
            unused.difference_update(hit)
            continue
        # vpc_parser can list the same file twice when two .vpc files in the
        # pair both name it; a repeated source is a duplicate object in the
        # archive, not a second compile.
        if path in seen:
            continue
        seen.add(path)
        print('    "{}"'.format(path))
    print(")")
    # A typo in an --exclude would silently do nothing, which is exactly the
    # kind of quiet miss this list exists to prevent.
    if unused:
        sys.stderr.write("--exclude matched nothing: {}\n".format(
            ", ".join(sorted(e.lstrip("/") for e in unused))))
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
