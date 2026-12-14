#!/usr/bin/env bash
# regress-remote.sh - tools/regress.sh on another machine: devserver by default
# (the owner's choice, 2026-11-12: the regressions off the shared build host,
# at most 8 emulators at once, niced so that machine's own work comes first).
#
#   tools/regress-remote.sh TIER [COMMIT]
#
# It sends COMMIT (default HEAD; uncommitted changes are not sent), keeps in
# step on the other machine what the tiers read (the toolchains, the emulator
# build and its ROMs, the fixtures, traces and game images, DOS-GL's mirrors
# and its ports' local repositories, GLOS's headers, and for DOS-Ports' builds
# dgk and GLOS's FM driver and SDK sources: rsync, so only changes
# travel), runs the tier there inside the dev container with the whole home
# mounted (nothing is built on that machine's own system), and brings the
# logs back to out/regress-remote/. Exit status: the tier's.
#
# One tier at a time there: the machine has one checkout (rgpu-regress), so a
# tier holds a lock on it (~/.cache/rgpu-regress.lock, flock) from the sync to
# the logs, and one that finds it held waits, saying whose it is (2026-12-14:
# a second tier checked its commit out under a running one). Its emulator is
# the commit's series' own (86Box-<key>), from a directory of its own there
# (~/.cache/mga-glide/86box-regress-<key>, REGRESS_BOX86_DIR for regress.sh):
# the shared link (86box/bin/86Box), which other jobs there run (GLOS's gates
# have their own, 86box-glosgate), is never changed; a key not built yet is
# built in that directory and added to 86box/bin beside the others.
#
# Environment: REGRESS_HOST (retro@devserver), REGRESS_JOBS (lanes, 4),
# LOOPA_MAX_VMS (emulators at once, 8), MGA_NICE (10), ONLY (as regress.sh), LOOPA_MIN_FREE_MB (8192: an
# emulator starts only while the machine has that much memory available) and LOOPA_OOM_FIRST (1: the kernel's
# out-of-memory killer ends our processes first): the owner's choice of 2026-11-17, as GLOS's gates there, after
# devserver ran out of memory with another project's job running. GLOS_REMOTE_SRC: the GLOS tree the tier builds
# against there (a checkout or a worktree of GLOS's, or `git archive <commit> include kernel/drv kernel/include sdk`
# unpacked: its include, kernel/drv, kernel/include and sdk are sent, to ~/glos-src there, and the tier runs with
# GLOS at it); unset: ~/GLOS's, as ~/GLOS is checked out (sent as GLOS/ there, the tier's default).
set -euo pipefail
tier=${1:?usage: tools/regress-remote.sh host|smoke|merge [COMMIT]}
root=$(cd "$(dirname "$0")/.." && pwd -P)
cd "$root"
commit=$(git rev-parse --verify "${2:-HEAD}^{commit}")
host=${REGRESS_HOST:-retro@devserver}
jobs=${REGRESS_JOBS:-4} vms=${LOOPA_MAX_VMS:-8} niceness=${MGA_NICE:-10}
minfree=${LOOPA_MIN_FREE_MB:-8192} oomfirst=${LOOPA_OOM_FIRST:-1}
glos_src=${GLOS_REMOTE_SRC:-} glos_env=
if [ -n "$glos_src" ]; then
    glos_src=$(cd "$glos_src" && pwd -P)
    [ -f "$glos_src/include/glos/api.h" ] || { echo "regress-remote: no $glos_src/include/glos/api.h" >&2; exit 2; }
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
paths=("$(optdir WATCOM)" "$(optdir DJGPP_PREFIX)"
       .cache/mga-glide/86box/roms .cache/mga-glide/fixtures .cache/mga-glide/traces .cache/mga-glide/loopa
       .cache/mga-glide/games .cache/mga-glide/dl .cache/dosgl/mirrors
       DOS-Ports GLOS/include DOSGAMES
       dgk GLOS/kernel/drv GLOS/kernel/include GLOS/sdk)   # (DOS-Ports' check-deps: dgk, and GLOS's FM driver and
                                                           # sdk/libglos that dgk's libraries build from; never GLOS-gate)
[ -x "$HOME/.cache/mga-glide/86box/bin/86Box-$key" ] && paths+=(".cache/mga-glide/86box/bin/86Box-$key")
present=()
for p in "${paths[@]}"; do [ -e "$HOME/$p" ] && present+=("$p"); done
echo "regress-remote: syncing ${#present[@]} paths to $host"
( cd "$HOME" && rsync -aR --delete --exclude __pycache__ --exclude /DOS-Ports/build --exclude /DOS-Ports/out --exclude /dgk/build \
    --exclude /DOS-Ports/dist "${present[@]}" "$host:" )
if [ -n "$glos_src" ]; then              # (GLOS_REMOTE_SRC: its four folders, as the tiers read them)
    gp=()
    for d in include kernel/drv kernel/include sdk; do [ -e "$glos_src/$d" ] && gp+=("$glos_src/./$d"); done
    rsync -aR --delete --exclude __pycache__ "${gp[@]}" "$host:glos-src/"
    glos_env="GLOS=\$HOME/glos-src "
    echo "regress-remote: GLOS from $glos_src ($(sed -n 's/^#define GLOS_MINOR *\([0-9]*\).*/API 2.\1/p' \
         "$glos_src/include/glos/api.h"))"
fi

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
    box=\$HOME/.cache/mga-glide/86box-regress-$key shared=\$HOME/.cache/mga-glide/86box
    mkdir -p \$box/bin
    ln -sfn ../86box/roms \$box/roms
    ln -sfn ../86box/src-$box86_commit \$box/src-$box86_commit
    if [ -x \$shared/bin/86Box-$key ]; then
        ln -sfn ../../86box/bin/86Box-$key \$box/bin/86Box
    else
        BOX86_DIR=\$box tools/dev tools/86box/build.sh > /dev/null
        cp -p \$box/bin/86Box-$key \$shared/bin/.86Box-$key.tmp && mv \$shared/bin/.86Box-$key.tmp \$shared/bin/86Box-$key
        ln -sfn ../../86box/bin/86Box-$key \$box/bin/86Box && rm -f \$box/bin/86Box-$key
    fi
    echo \"regress-remote: emulator \$(readlink -f \$box/bin/86Box), the shared link \$(readlink \$shared/bin/86Box)\"
    tools/dev env ${glos_env}REGRESS_JOBS=$jobs ONLY='${ONLY:-}' REGRESS_BOX86_DIR=\$box tools/regress.sh $tier" || rc=$?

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
