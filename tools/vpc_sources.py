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
    "game/client": {
        "files": ["client_base.vpc", "client_hl2.vpc"],
        "defines": [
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
    parser.add_argument("--output-variable", required=True)
    # Paths (relative to the project dir, forward slashes) to drop from the
    # emitted list. The caller supplies a reason in its own comment.
    parser.add_argument("--exclude", action="append", default=[])
    args = parser.parse_args()

    if args.project not in PROJECTS:
        sys.stderr.write(
            "unknown project {!r}; known: {}\n".format(
                args.project, ", ".join(sorted(PROJECTS))))
        return 2

    project = PROJECTS[args.project]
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
