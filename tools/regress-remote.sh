#!/usr/bin/env bash
# regress-remote.sh - tools/regress.sh on another machine: devserver by default
# (the owner's choice, 2026-11-12: the regressions off the shared build host,
# at most 8 emulators at once, niced so that machine's own work comes first).
#
#   tools/regress-remote.sh TIER [COMMIT]
#
# It sends COMMIT (default HEAD; uncommitted changes are not sent), keeps in
# step on the other machine what the tiers read (rsync, so only changes
# travel), runs the tier there inside the dev container with the whole home
# mounted (nothing is built on that machine's own system), and brings the
# logs back to out/regress-remote/. Exit status: the tier's.
#
# What the tiers read goes there two ways, as dgk's tools/remote.sh sends its own (2026-12-22: other sessions'
# runners use the machine too, GLOS's gates and dgk's games, and their running suites read the same home; this
# script's rsync --delete into it could take a file from under one, or put another version of a tree in its place):
#   shared inputs, at the same paths as here, added to and updated, never deleted from (rsync's temp-and-rename
#     leaves a file a running job has open as it was): the toolchains, the emulator's ROMs, the fixtures, traces,
#     Loop A's and the games' images and the downloads in ~/.cache/mga-glide, DOS-GL's mirrors (~/.cache/dosgl/mirrors)
#     and ~/DOSGAMES; never their lock files (*.lock: a job there may hold one; a copy would be another file), nor the
#     parent directories' attributes; the commit's emulator (86Box-<key>, every runner's) only when it is missing
#     there, never replaced;
#   its own, in a private root there (~/rgpu-regress-deps; --delete only inside it), the trees other runners may hold
#     at other versions: DOS-Ports (the tier's DOSPORTS), dgk (DGK) and GLOS's include, kernel/drv, kernel/include
#     and sdk (GLOS); and the commit's checkout, ~/rgpu-regress (fed by its own ~/rgpu-regress.git).
# (Loop A's emulator slots, ~/.cache/mga-glide/loopa-slots, stay the shared cache's: LOOPA_MAX_VMS counts every
# runner's emulators.)
#
# One tier at a time there: the machine has one checkout (rgpu-regress), so a
# tier holds a lock on it (~/.cache/rgpu-regress.lock, flock) from the sync to
# the logs, and one that finds it held waits, saying whose it is (2026-12-14:
# a second tier checked its commit out under a running one). Its emulator is
# the commit's series' own (86Box-<key>), from a directory of its own in the
# private root (86box-<key>: links to the shared build and ROMs;
# REGRESS_BOX86_DIR for regress.sh): the shared link (86box/bin/86Box), which
# other jobs there run, is never changed. A key built nowhere yet is built in
# the private root (86box-build, with ROMs of its own; the shared 86Box source
# only read) and added to 86box/bin beside the others.
#
# Environment: REGRESS_HOST (retro@devserver), REGRESS_JOBS (lanes, 4),
# LOOPA_MAX_VMS (emulators at once, 8), MGA_NICE (10), ONLY (as regress.sh), LOOPA_MIN_FREE_MB (8192: an
# emulator starts only while the machine has that much memory available) and LOOPA_OOM_FIRST (1: the kernel's
# out-of-memory killer ends our processes first): the owner's choice of 2026-11-17, as GLOS's gates there, after
# devserver ran out of memory with another project's job running. GLOS_REMOTE_SRC: the GLOS tree the tier builds
# against there (a checkout or a worktree of GLOS's, or `git archive <commit> include kernel/drv kernel/include sdk`
# unpacked: its include, kernel/drv, kernel/include and sdk are sent); unset: ~/GLOS's, as ~/GLOS is checked out.
# Either goes to the private root's GLOS there. (DOS-Ports and dgk: ~/DOS-Ports and ~/dgk, as checked out.)
set -euo pipefail
tier=${1:?usage: tools/regress-remote.sh host|smoke|merge [COMMIT]}
root=$(cd "$(dirname "$0")/.." && pwd -P)
cd "$root"
commit=$(git rev-parse --verify "${2:-HEAD}^{commit}")
host=${REGRESS_HOST:-retro@devserver}
jobs=${REGRESS_JOBS:-4} vms=${LOOPA_MAX_VMS:-8} niceness=${MGA_NICE:-10}
minfree=${LOOPA_MIN_FREE_MB:-8192} oomfirst=${LOOPA_OOM_FIRST:-1}
deps=rgpu-regress-deps                  # (the private root there, relative to its home)
glos_src=${GLOS_REMOTE_SRC:-}
if [ -n "$glos_src" ]; then
    glos_src=$(cd "$glos_src" && pwd -P)
    [ -f "$glos_src/include/glos/api.h" ] || { echo "regress-remote: no $glos_src/include/glos/api.h" >&2; exit 2; }
else
    glos_src=$HOME/GLOS
fi
if [ -z "${2:-}" ] && [ -n "$(git status --porcelain --untracked-files=no)" ]; then
    echo "regress-remote: uncommitted changes are not sent; running $(git log -1 --format='%h' "$commit")" >&2
fi

# ---- what the tiers read, in step (paths relative to both homes) -------------
show() { git show "$commit:$1"; }
box86_commit=$(show tools/setup/versions.mk | sed -n 's/^BOX86_COMMIT *:= *//p')
key=$( { echo "$box86_commit"; show tools/86box/series;
         show tools/86box/series | grep -v '^#' | while read -r p; do [ -n "$p" ] && show "tools/86box/patches/$p"; done; } \
       | sha256sum | cut -c1-16)
optdir() { show config.mk | sed -n "s|^$1 *?= *\$(HOME)/||p"; }

# ---- one tier at a time there: the lock, held until this script ends ----------
# (A connection that holds ~/.cache/rgpu-regress.lock open and locked until its input closes: at the end, or when
# this script dies, which ends the connection. While another holds it: a line a minute naming the holder.)
owner="$tier $(git log -1 --format=%h "$commit") from $(hostname -s):$root, since $(date '+%Y-%m-%d %H:%M:%S')"
coproc LOCK { ssh -o BatchMode=yes "$host" "mkdir -p .cache
    exec 9>>.cache/rgpu-regress.lock
    until flock -n 9; do
        echo \"regress-remote: $host busy with \$(cat .cache/rgpu-regress.owner 2>/dev/null || echo 'a tier'): waiting\" >&2
        flock -w 60 9 && break
    done
    printf '%s\n' '$owner' > .cache/rgpu-regress.owner
    echo locked
    cat > /dev/null
    rm -f .cache/rgpu-regress.owner"; }
got=
read -r got <&"${LOCK[0]}" || true
[ "$got" = locked ] || { echo "regress-remote: no lock on $host" >&2; exit 1; }
echo "regress-remote: $host locked for this tier"
# The shared inputs: added to and updated, never deleted from (no --delete), never a lock file, the parent
# directories left as they are there (--no-implied-dirs); the emulator only when it is missing there. NASM for the merge
# tier's gl-build-duke (DOS-Ports' tools/duke3d/build.sh looks for it at ~/.local/opt/nasm-2.16.03).
paths=("$(optdir WATCOM)" "$(optdir DJGPP_PREFIX)" .local/opt/nasm-2.16.03
       .cache/mga-glide/86box/roms .cache/mga-glide/fixtures .cache/mga-glide/traces .cache/mga-glide/loopa
       .cache/mga-glide/games .cache/mga-glide/dl .cache/dosgl/mirrors DOSGAMES)
present=()
for p in "${paths[@]}"; do [ -e "$HOME/$p" ] && present+=("$p"); done
echo "regress-remote: syncing ${#present[@]} shared inputs to $host (added to and updated, nothing deleted)"
( cd "$HOME" && rsync -aR --no-implied-dirs --exclude __pycache__ --exclude '*.lock' "${present[@]}" "$host:" )
box86=.cache/mga-glide/86box/bin/86Box-$key
if [ -x "$HOME/$box86" ]; then
    ( cd "$HOME" && rsync -aR --no-implied-dirs --ignore-existing "$box86" "$host:" )
fi
# Its own trees, in the private root (--delete inside it only): DOS-Ports and dgk (DOS-Ports' check-deps: dgk, and
# GLOS's FM driver and sdk/libglos that dgk's libraries build from), GLOS's four folders as the tiers read them. A
# tree missing here is removed there (the tier says SKIP, as it would here).
ssh -o BatchMode=yes "$host" "mkdir -p $deps"
mine() {    # SRC NAME [RSYNC OPTION...]: SRC's files as $deps/NAME there
    local src=$1 name=$2; shift 2
    if [ -d "$src" ]; then
        rsync -a --delete --exclude __pycache__ "$@" "$src/" "$host:$deps/$name/"
    else
        ssh -o BatchMode=yes "$host" "rm -rf $deps/$name"
    fi
}
mine "$HOME/DOS-Ports" DOS-Ports --exclude /build --exclude /out --exclude /dist
mine "$HOME/dgk" dgk --exclude /build
mine "$glos_src" GLOS --delete-excluded --include '/include/***' --include /kernel/ --include '/kernel/drv/***' \
    --include '/kernel/include/***' --include '/sdk/***' --exclude '*'
api=$(sed -n 's/^#define GLOS_MINOR *\([0-9]*\).*/ (API 2.\1)/p' "$glos_src/include/glos/api.h" 2>/dev/null || true)
echo "regress-remote: its own DOS-Ports, dgk and GLOS in ~/$deps there; GLOS from $glos_src$api"

# ---- the commit, checked out there --------------------------------------------
ssh -o BatchMode=yes "$host" '[ -d rgpu-regress.git ] || git init -q --bare rgpu-regress.git
    git --git-dir=rgpu-regress.git symbolic-ref HEAD refs/heads/regress'
git push -q --force "$host:rgpu-regress.git" "$commit:refs/heads/regress"
echo "regress-remote: $tier at $(git log -1 --format='%h %s' "$commit" | cut -c1-70) on $host" \
     "(lanes $jobs, emulators $vms, nice $niceness)"
rc=0
ssh -o BatchMode=yes "$host" "set -e
    [ -d rgpu-regress ] || git clone -q rgpu-regress.git rgpu-regress
    cd rgpu-regress
    git fetch -q origin regress
    git checkout -q --detach $commit
    git clean -fdq
    git submodule update -q --init --depth 1 || git submodule update -q --init   # (older git: no --filter)
    export MGA_EXTRA_DIR=\$HOME MGA_NICE=$niceness LOOPA_MAX_VMS=$vms LOOPA_MIN_FREE_MB=$minfree LOOPA_OOM_FIRST=$oomfirst
    deps=\$HOME/$deps shared=\$HOME/.cache/mga-glide/86box
    box=\$deps/86box-$key
    if [ ! -x \$shared/bin/86Box-$key ]; then       # (built nowhere yet: built in the private root, then added)
        build=\$deps/86box-build src=\$deps/86box-build/src-$box86_commit
        mkdir -p \$build
        [ ! -L \$src ] || rm -f \$src
        [ -e \$src ] || [ ! -d \$shared/src-$box86_commit/.git ] || ln -s \$shared/src-$box86_commit \$src
        BOX86_DIR=\$build tools/dev tools/86box/build.sh > /dev/null
        if [ ! -e \$shared/bin/86Box-$key ]; then
            mkdir -p \$shared/bin
            cp -p \$build/bin/86Box-$key \$shared/bin/.86Box-$key.tmp.\$\$
            mv -n \$shared/bin/.86Box-$key.tmp.\$\$ \$shared/bin/86Box-$key
            rm -f \$shared/bin/.86Box-$key.tmp.\$\$
        fi
        rm -f \$build/bin/86Box-$key \$build/bin/86Box
    fi
    mkdir -p \$box/bin
    ln -sfn \$shared/bin/86Box-$key \$box/bin/86Box
    ln -sfn \$shared/roms \$box/roms
    echo \"regress-remote: emulator \$(readlink -f \$box/bin/86Box), the shared link \$(readlink \$shared/bin/86Box)\"
    tools/dev env GLOS=\$deps/GLOS DGK=\$deps/dgk DOSPORTS=\$deps/DOS-Ports REGRESS_JOBS=$jobs ONLY='${ONLY:-}' \
        REGRESS_BOX86_DIR=\$box tools/regress.sh $tier" || rc=$?

# ---- the logs, back here ------------------------------------------------------
latest=$(ssh -o BatchMode=yes "$host" "ls -td rgpu-regress/out/regress/$tier-* 2>/dev/null | head -1")
if [ -n "$latest" ]; then
    dest=$root/out/regress-remote/${host#*@}-$(basename "$latest")
    mkdir -p "$dest"
    rsync -a "$host:$latest/" "$dest/"
    echo "regress-remote: logs in $dest"
fi
eval "exec ${LOCK[1]}>&-"                       # (the lock given back: its connection's input closed)
wait "$LOCK_PID" 2>/dev/null || true
exit $rc
