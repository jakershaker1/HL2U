#!/usr/bin/env python3
"""Emit a CMake source list from a Nilusr VPC project pair."""

import argparse
import os
import sys


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--nilusr", required=True)
    parser.add_argument("--project", required=True)
    parser.add_argument("--output-variable", required=True)
    args = parser.parse_args()

    nilusr = os.path.abspath(args.nilusr)
    project_dir = os.path.join(nilusr, args.project)
    parser_dir = os.path.join(nilusr, "scripts", "waifulib")
    sys.path.insert(0, parser_dir)

    import vpc_parser

    class Environment:
        pass

    environment = Environment()
    environment.SUBPROJECT_PATH = [project_dir]
    environment.DEFINES = [
        "GAME_DLL",
        "HL2_DLL",
        "SWDS",
        "USES_SAVERESTORE",
        "DISABLE_STEAM",
        "NO_STEAM",
        "VERSION_SAFE_STEAM_API_INTERFACES",
    ]

    project_files = ["server_base.vpc", "server_hl2.vpc"]
    result = vpc_parser.parse_vpcs(environment, project_files, "../..")

    print("set({}".format(args.output_variable))
    for source in result["sources"]:
        path = os.path.normpath(os.path.join(project_dir, source)).replace("\\", "/")
        print('    "{}"'.format(path))
    print(")")


if __name__ == "__main__":
    main()
