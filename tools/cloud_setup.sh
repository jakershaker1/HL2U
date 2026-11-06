#!/usr/bin/env bash
# Setup script for Claude Code cloud sessions (Ubuntu 24.04, runs as root).
#
# Installs what a Wii U build needs on a plain Linux container:
#   1. devkitPro (devkitPPC + wut + wiiu-cmake + ppc portlibs incl. freetype)
#      under /opt/devkitpro
#   2. DEVKITPRO / DEVKITPPC / PATH for every later shell
#   3. tools/bin/latte-assembler, the host shader assembler (if the repo is
#      already checked out when this runs)
#
# Why the toolchain comes out of a container image: the cloud sessions'
# network policy blocks apt.devkitpro.org and pkg.devkitpro.org, so neither
# the install-devkitpro-pacman script nor dkp-pacman can reach their
# packages. devkitPro's official devkitpro/devkitppc Docker image holds the
# same packages already installed (wiiu-dev + ppc-portlibs + wiiu-portlibs),
# and Google's Docker Hub cache (mirror.gcr.io) serves it without Docker Hub's
# shared-IP pull limit. We read the layers straight off the registry and
# unpack only /opt/devkitpro — no Docker daemon needed.
#
# Paste this whole file into the cloud environment's "Setup script" field.
# It is self-contained on purpose: the session may check out a branch that
# does not have this file. It can also be run by hand from a checkout. Safe
# to re-run: every step is skipped when its output already exists.

set -euo pipefail

DEVKITPRO=/opt/devkitpro
REGISTRY=https://mirror.gcr.io/v2/devkitpro/devkitppc
IMAGE_TAG=latest

log() { echo "==> $*"; }

# --- 1. devkitPro ---------------------------------------------------------

if [ -x "$DEVKITPRO/devkitPPC/bin/powerpc-eabi-gcc" ] \
    && [ -f "$DEVKITPRO/cmake/WiiU.cmake" ] \
    && [ -d "$DEVKITPRO/wut" ]; then
    log "devkitPro already installed in $DEVKITPRO"
else
    log "fetching devkitpro/devkitppc:$IMAGE_TAG manifest from mirror.gcr.io"
    ACCEPT='application/vnd.oci.image.index.v1+json, application/vnd.docker.distribution.manifest.list.v2+json, application/vnd.oci.image.manifest.v1+json, application/vnd.docker.distribution.manifest.v2+json'

    index=$(curl -fsSL --retry 4 -H "Accept: $ACCEPT" "$REGISTRY/manifests/$IMAGE_TAG")
    digest=$(printf '%s' "$index" | python3 -c '
import json, sys
m = json.load(sys.stdin)
for e in m.get("manifests", []):
    p = e.get("platform", {})
    if p.get("os") == "linux" and p.get("architecture") == "amd64":
        print(e["digest"]); break
')
    manifest=$(curl -fsSL --retry 4 -H "Accept: $ACCEPT" "$REGISTRY/manifests/$digest")
    layers=$(printf '%s' "$manifest" | python3 -c '
import json, sys
for l in json.load(sys.stdin)["layers"]:
    print(l["digest"], l["size"])
')

    rm -rf "$DEVKITPRO"
    # Layers apply in order; each one's /opt/devkitpro entries (and
    # whiteouts) are replayed onto the filesystem. devkitARM is skipped:
    # the image ships it for other consoles, this port never uses it.
    while read -r layer size; do
        log "layer ${layer:7:12} ($((size / 1048576)) MB)"
        curl -fsSL --retry 4 "$REGISTRY/blobs/$layer" | python3 -c '
import os, shutil, sys, tarfile

PREFIX = "opt/devkitpro"
SKIP = "opt/devkitpro/devkitARM"
# filter= only exists from Python 3.12 (and late 3.8-3.11 point releases).
KW = {"filter": "fully_trusted"} if hasattr(tarfile, "fully_trusted_filter") else {}

def remove(path):
    if os.path.islink(path) or os.path.isfile(path):
        os.remove(path)
    elif os.path.isdir(path):
        shutil.rmtree(path)

with tarfile.open(fileobj=sys.stdin.buffer, mode="r|gz") as tar:
    for m in tar:
        name = m.name.lstrip("./")
        if not (name == PREFIX or name.startswith(PREFIX + "/")):
            continue
        if name == SKIP or name.startswith(SKIP + "/"):
            continue
        d, base = os.path.split(name)
        if base == ".wh..wh..opq":          # opaque dir: drop earlier contents
            target = "/" + d
            if os.path.isdir(target):
                for c in os.listdir(target):
                    remove(os.path.join(target, c))
            continue
        if base.startswith(".wh."):         # whiteout: file deleted in this layer
            remove("/" + os.path.join(d, base[4:]))
            continue
        target = "/" + name
        if not m.isdir() and (os.path.lexists(target)):
            remove(target)
        tar.extract(m, "/", **KW)
'
    done <<< "$layers"

    [ -x "$DEVKITPRO/devkitPPC/bin/powerpc-eabi-gcc" ] || {
        echo "devkitPPC missing after extraction" >&2; exit 1; }
    log "devkitPro installed: $("$DEVKITPRO/devkitPPC/bin/powerpc-eabi-gcc" --version | head -1)"
fi

# --- 2. Environment -------------------------------------------------------

ENV_BLOCK="export DEVKITPRO=$DEVKITPRO
export DEVKITPPC=$DEVKITPRO/devkitPPC
case \":\$PATH:\" in *\":$DEVKITPRO/tools/bin:\"*) ;; *) export PATH=\"$DEVKITPRO/tools/bin:$DEVKITPRO/devkitPPC/bin:\$PATH\" ;; esac"

printf '%s\n' "$ENV_BLOCK" > /etc/profile.d/devkitpro.sh
# Non-login shells (including Claude Code's Bash tool) read ~/.bashrc, not
# /etc/profile.d, so hook it there too.
if ! grep -q '/etc/profile.d/devkitpro.sh' "$HOME/.bashrc" 2>/dev/null; then
    echo '[ -f /etc/profile.d/devkitpro.sh ] && . /etc/profile.d/devkitpro.sh' >> "$HOME/.bashrc"
fi
. /etc/profile.d/devkitpro.sh

# --- 3. latte-assembler (host tool, lives in the gitignored tools/bin) ----

REPO=""
for d in "${CLAUDE_PROJECT_DIR:-}" \
         "$(cd "$(dirname "${BASH_SOURCE[0]:-$0}")/.." 2>/dev/null && pwd)" \
         "$PWD" /home/user/HL2U; do
    if [ -n "$d" ] && [ -f "$d/tools/latte-assembler/build.sh" ]; then
        REPO=$d; break
    fi
done

if [ -z "$REPO" ]; then
    log "repo not checked out yet - skipping latte-assembler" \
        "(run: sh tools/latte-assembler/build.sh)"
elif [ -x "$REPO/tools/bin/latte-assembler" ]; then
    log "latte-assembler already built"
else
    log "building latte-assembler in $REPO"
    sh "$REPO/tools/latte-assembler/build.sh"
fi

log "done. Build with: ./tools/build_wiiu.sh"
