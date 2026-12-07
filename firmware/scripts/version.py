# SPDX-License-Identifier: MIT
#
# PlatformIO pre-script: stamps AquaLink's version into the build. Task FW-01, adapted
# from GateLink's scripts/version.py.
#
# AQUALINK_VERSION is the release a person chose (`custom_aqualink_version`).
# AQUALINK_GIT is the commit actually built; a -dirty suffix matches no commit.
# Only main.cpp gets AQUALINK_GIT: a define that changes every commit, set project-wide,
# would recompile the framework every time and defeat CI's cache.

import os
import subprocess

Import("env")  # noqa: F821 - provided by PlatformIO's SCons environment

version = env.GetProjectOption("custom_aqualink_version", "0.0.0")

try:
    git = subprocess.check_output(
        ["git", "describe", "--always", "--dirty", "--abbrev=7"],
        cwd=env["PROJECT_DIR"],
        stderr=subprocess.DEVNULL,
    ).decode().strip()
except Exception:  # not a checkout, or no git on PATH
    git = "unknown"

env.Append(CPPDEFINES=[("AQUALINK_VERSION", env.StringifyMacro(version))])

GIT_USERS = {os.path.join(env.subst("$PROJECT_SRC_DIR"), "main.cpp")}


def stamp_git(env, node):
    if node.srcnode().get_abspath() not in GIT_USERS:
        return node
    stamped = env.Clone()
    stamped.Append(CPPDEFINES=[("AQUALINK_GIT", env.StringifyMacro(git))])
    return stamped.Object(node)


env.AddBuildMiddleware(stamp_git)
