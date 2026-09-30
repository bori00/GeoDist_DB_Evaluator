# Single-hot-write workload sets.
#
# Configuration only -- no logic. This file is sourced by simulation_evals.sh, which then runs
# these entries exactly like the ones declared inline there.
#
# Same shape as HOT_COLD_Simple_Workload, with one change: every transaction category writes
# exactly one key, and it is a Hot key. That isolates write contention on the hot keys from
# everything else the original sets mix in. Three variants, differing only in the read set:
#
#   single hot write             reads untouched, so a multi-region transaction still reads
#                                across regions (3 Hot + 3 Cold) -- only the write set shrinks.
#   single hot read write        one Hot read and one Hot write, nothing else. Cold untouched.
#   single hot write no reads    no reads at all: the one Hot write and nothing else. Keeps the
#                                read refresh on a timestamp push, which for a write-only
#                                transaction verifies nothing yet costs a WRTT
#                                (no_skip_read_refresh_on_empty_read_set = true).
#   ... no readrefresh           the same workloads with that refresh skipped, as real CockroachDB
#                                does when a transaction has no refresh spans. Cockroach only:
#                                2PL has no read refresh at all, so a Spanner pair would be a
#                                duplicate run of the row above it.
#
# All three share the phase latencies of the corresponding HOT_COLD_Simple_Workload set, so the
# timeline is held fixed and only the key sets differ.
#
# Only Spanner and Cockroach have these sets, and only at WRTT 100 ms with the no_clock_error
# environment: the point is the access pattern, so the clock is held at its baseline rather than
# swept. Every row exports the waiting-queue depth, which is the quantity a single shared write
# key is expected to move.
#
# Spanner_allow_late_wound rows run the _allow_late_wound copies (allow_wound_after_prepare = true).
#
# Row format: EvalName|Binary|WorkloadDir

_SHW_SETS="
Spanner MRR single hot write|$SPANNER_BIN|simulations/2pl/HOT_COLD_Single_Hot_Write_MRR_WRTT100ms
Spanner SRR single hot write|$SPANNER_BIN|simulations/2pl/HOT_COLD_Single_Hot_Write_SRR_WRTT100ms
Cockroach MRR single hot write|$COCKROACH_BIN|simulations/cockroach/HOT_COLD_SINGLE_HOT_WRITE_MRR_WRTT100ms
Cockroach SRR single hot write|$COCKROACH_BIN|simulations/cockroach/HOT_COLD_SINGLE_HOT_WRITE_SRR_WRTT100ms
Spanner MRR single hot read write|$SPANNER_BIN|simulations/2pl/HOT_COLD_Single_Hot_Read_Write_MRR_WRTT100ms
Spanner SRR single hot read write|$SPANNER_BIN|simulations/2pl/HOT_COLD_Single_Hot_Read_Write_SRR_WRTT100ms
Cockroach MRR single hot read write|$COCKROACH_BIN|simulations/cockroach/HOT_COLD_SINGLE_HOT_READ_WRITE_MRR_WRTT100ms
Cockroach SRR single hot read write|$COCKROACH_BIN|simulations/cockroach/HOT_COLD_SINGLE_HOT_READ_WRITE_SRR_WRTT100ms
Spanner MRR single hot write no reads|$SPANNER_BIN|simulations/2pl/HOT_COLD_Single_Hot_Write_No_Reads_MRR_WRTT100ms
Spanner SRR single hot write no reads|$SPANNER_BIN|simulations/2pl/HOT_COLD_Single_Hot_Write_No_Reads_SRR_WRTT100ms
Spanner_allow_late_wound MRR single hot write|$SPANNER_BIN|simulations/2pl/HOT_COLD_Single_Hot_Write_MRR_WRTT100ms_allow_late_wound
Spanner_allow_late_wound SRR single hot write|$SPANNER_BIN|simulations/2pl/HOT_COLD_Single_Hot_Write_SRR_WRTT100ms_allow_late_wound
Spanner_allow_late_wound MRR single hot read write|$SPANNER_BIN|simulations/2pl/HOT_COLD_Single_Hot_Read_Write_MRR_WRTT100ms_allow_late_wound
Spanner_allow_late_wound SRR single hot read write|$SPANNER_BIN|simulations/2pl/HOT_COLD_Single_Hot_Read_Write_SRR_WRTT100ms_allow_late_wound
Spanner_allow_late_wound MRR single hot write no reads|$SPANNER_BIN|simulations/2pl/HOT_COLD_Single_Hot_Write_No_Reads_MRR_WRTT100ms_allow_late_wound
Spanner_allow_late_wound SRR single hot write no reads|$SPANNER_BIN|simulations/2pl/HOT_COLD_Single_Hot_Write_No_Reads_SRR_WRTT100ms_allow_late_wound
Cockroach MRR single hot write no reads|$COCKROACH_BIN|simulations/cockroach/HOT_COLD_SINGLE_HOT_WRITE_NO_READS_MRR_WRTT100ms
Cockroach SRR single hot write no reads|$COCKROACH_BIN|simulations/cockroach/HOT_COLD_SINGLE_HOT_WRITE_NO_READS_SRR_WRTT100ms
Cockroach MRR single hot write no reads no readrefresh|$COCKROACH_BIN|simulations/cockroach/HOT_COLD_SINGLE_HOT_WRITE_NO_READS_NO_READREFRESH_MRR_WRTT100ms
Cockroach SRR single hot write no reads no readrefresh|$COCKROACH_BIN|simulations/cockroach/HOT_COLD_SINGLE_HOT_WRITE_NO_READS_NO_READREFRESH_SRR_WRTT100ms
"

while IFS="|" read -r _label _bin _set; do
    [ -n "$_label" ] || continue
    _dir="$SCRIPT_DIR/$_set"
    EVALUATIONS+=(
        "${_label}|$_bin|$_dir|$_dir/no_clock_error/environment.json|$_dir/no_clock_error|--export-waiting-queue-stats"
    )
done <<< "$_SHW_SETS"

unset _label _bin _set _dir _SHW_SETS
