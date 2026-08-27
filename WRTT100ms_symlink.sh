#!/usr/bin/env bash
#
# Replaces each original workload set with a symlink to its _WRTT100ms counterpart.
#
# Run this only after WRTT100ms_copy.sh: it deletes the original directory outright, so the data
# must already exist in the target. Every pair is verified byte-for-byte with `diff -r` before
# anything is removed, and a single mismatch aborts the whole run before the first deletion.
#
# The point is to keep the old paths working -- eval sets, notebooks and committed references all
# still say HOT_COLD_Simple_Workload_MRR -- while the data lives in exactly one place under its
# WRTT-qualified name.
#
# The symlink is relative (just the sibling's name), so the repository stays portable.
set -u

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

SETS=(
    "simulations/2pl/HOT_COLD_Simple_Workload_MRR"
    "simulations/2pl/HOT_COLD_Simple_Workload_MRR_SingleRegionSpanner"
    "simulations/2pl/HOT_COLD_Simple_Workload_SRR"
    "simulations/cockroach/HOT_COLD_SIMPLE_WORKLOAD_MRR"
    "simulations/cockroach/HOT_COLD_SIMPLE_WORKLOAD_SRR"
    "simulations/dsql/HOT_COLD_SIMPLE_WORKLOAD_MRR"
    "simulations/ssi/HOT_COLD_SIMPLE_WORKLOAD_SRR_1_attempt"
    "simulations/ssi/HOT_COLD_SIMPLE_WORKLOAD_SRR_3_attempts"
    "simulations/sunstorm/HOT_COLD_SIMPLE_WORKLOAD_SRR"
)

DRY_RUN=0
ASSUME_YES=0

usage() {
    cat <<'USAGE'
Usage: WRTT100ms_symlink.sh [-n|--dry-run] [-y|--yes] [-h|--help]

Deletes each original workload set and replaces it with a symlink to its _WRTT100ms counterpart.
Refuses unless every pair already compares equal, so run WRTT100ms_copy.sh first.

  -n, --dry-run   Verify the pairs and report what would happen. Deletes nothing.
  -y, --yes       Skip the confirmation prompt.
  -h, --help      Show this message.
USAGE
}

while [ "$#" -gt 0 ]; do
    case "$1" in
        -n|--dry-run) DRY_RUN=1 ;;
        -y|--yes)     ASSUME_YES=1 ;;
        -h|--help)    usage; exit 0 ;;
        *)            echo "Error: unknown option '$1'"; echo ""; usage; exit 1 ;;
    esac
    shift
done

# ---------------------------------------------------------------------------
# Verify every pair before touching anything. This is the whole safety story:
# once a directory is removed there is nothing to fall back on but git.
# ---------------------------------------------------------------------------
echo "Verifying that every set is fully present in its _WRTT100ms counterpart..."
MISMATCHED=()
for set_dir in "${SETS[@]}"; do
    src="$SCRIPT_DIR/$set_dir"
    dst="${SCRIPT_DIR}/${set_dir}_WRTT100ms"

    if [ -L "$src" ]; then
        echo "  [SKIP]  $set_dir is already a symlink"
        continue
    fi
    if [ ! -d "$src" ]; then
        echo "  [ERROR] source not found: $set_dir"; MISMATCHED+=("$set_dir"); continue
    fi
    if [ ! -d "$dst" ]; then
        echo "  [ERROR] target not found: ${set_dir}_WRTT100ms"; MISMATCHED+=("$set_dir"); continue
    fi

    # -r recursive, -q names differing files only. Empty output means the two trees are identical
    # in both directions, which is stricter than "everything was copied" and is what justifies
    # deleting the original.
    if diff -r -q "$src" "$dst" > /tmp/wrtt100_diff.$$ 2>&1; then
        echo "  [OK]    $set_dir"
    else
        echo "  [DIFFER] $set_dir"
        head -5 /tmp/wrtt100_diff.$$ | sed 's/^/            /'
        lines=$(wc -l < /tmp/wrtt100_diff.$$)
        [ "$lines" -gt 5 ] && echo "            ... and $((lines - 5)) more"
        MISMATCHED+=("$set_dir")
    fi
    rm -f /tmp/wrtt100_diff.$$
done

if [ "${#MISMATCHED[@]}" -gt 0 ]; then
    echo ""
    echo "Refusing to delete anything: ${#MISMATCHED[@]} set(s) do not match their counterpart."
    echo "Run ./WRTT100ms_copy.sh first, then re-run this."
    exit 1
fi

TO_LINK=()
for set_dir in "${SETS[@]}"; do
    [ -L "$SCRIPT_DIR/$set_dir" ] || TO_LINK+=("$set_dir")
done

if [ "${#TO_LINK[@]}" -eq 0 ]; then
    echo ""; echo "Nothing to do: every set is already a symlink."; exit 0
fi

echo ""
echo "Would replace ${#TO_LINK[@]} director(ies) with symlinks:"
for set_dir in "${TO_LINK[@]}"; do
    echo "  $set_dir -> $(basename "${set_dir}_WRTT100ms")"
done

if [ "$DRY_RUN" -eq 1 ]; then
    echo ""; echo "Dry run -- nothing was deleted."; exit 0
fi

if [ "$ASSUME_YES" -eq 0 ]; then
    echo ""
    echo "This DELETES those directories. They are tracked in git, so recovery is possible,"
    echo "but only from a commit -- uncommitted results in them would be gone for good."
    printf "Type 'delete' to continue: "
    read -r reply
    if [ "$reply" != "delete" ]; then echo "Aborted."; exit 1; fi
fi

for set_dir in "${TO_LINK[@]}"; do
    src="$SCRIPT_DIR/$set_dir"
    target_name="$(basename "${set_dir}_WRTT100ms")"
    echo "Replacing $set_dir"
    rm -rf "$src"
    # Relative target: the two are siblings, so the link works from any checkout location.
    ln -s "$target_name" "$src"
done

echo ""
echo "Replaced ${#TO_LINK[@]} director(ies) with symlinks."
echo "Note for git: this shows up as a large deletion plus one new symlink per set."
