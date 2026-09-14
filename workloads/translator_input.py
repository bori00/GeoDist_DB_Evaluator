"""Shared input resolution for the analytical-to-simulation workload translators.

Translators come in two kinds, and both end up naming their output set <name>_WRTT<value>ms:

  - Most read a phase-latency CSV, so they take the directory holding one WRTT's CSVs, as produced
    by run_phase_latencies.sh, and derive the WRTT from it (resolve_from_phase_latencies).
  - SSI and Sunstorm derive their latencies from the workload alone, so there is no CSV to point
    them at and they take the WRTT value directly (resolve_from_wrtt).

Keeping both here rather than copied into each translator means the directory-name convention, the
WRTT fallback and the output naming have one definition, not eight.
"""

import glob
import json
import os
import re
import sys

_WRTT_IN_DIR_NAME = re.compile(r'WRTT(\d+)ms')


def wrtt_of_directory(phase_latencies_dir):
    """The WRTT a phase-latencies directory was generated at, in ms.

    Read from the directory name (`phase_latencies_WRTT50ms`) when it says so, else from the
    `environment.wrtt_ms` of a config inside it -- the configs are the authority, the name is just
    the convention, and a directory that follows neither cannot be translated.
    """
    match = _WRTT_IN_DIR_NAME.search(os.path.basename(os.path.normpath(phase_latencies_dir)))
    if match:
        return int(match.group(1))

    for config_path in sorted(glob.glob(os.path.join(phase_latencies_dir, 'config_for_phase_latencies*.json'))):
        with open(config_path, 'r', encoding='utf-8') as f:
            wrtt = json.load(f).get('environment', {}).get('wrtt_ms')
        if wrtt is not None:
            return int(wrtt)

    print(f"Error: cannot tell which WRTT '{phase_latencies_dir}' holds. Name it "
          f"phase_latencies_WRTT<value>ms, or leave a config_for_phase_latencies*.json in it.")
    sys.exit(1)


def resolve_from_phase_latencies(argv, csv_basename, output_parent, output_name, usage_hint,
                                 extra_usage=""):
    """Resolves one translator's inputs and output from its command line.

    @param argv sys.argv.
    @param csv_basename The phase-latency CSV this translator reads, e.g. "spanner_latency_phases_results.csv".
    @param output_parent Absolute path of the simulator's directory, e.g. <root>/simulations/2pl.
    @param output_name Base name of the output set, which gains the _WRTT<value>ms suffix.
    @param usage_hint Example invocation, shown when the argument is missing.
    @param extra_usage Any further arguments the caller takes, for the usage line.

    @return (csv_filepath, wrtt_ms, output_dir)
    """
    if len(argv) < 2:
        print(f"Usage: {os.path.basename(argv[0])} <phase_latencies_directory>{extra_usage}")
        print(f"  e.g. {usage_hint}")
        sys.exit(1)

    phase_latencies_dir = os.path.abspath(argv[1])
    if not os.path.isdir(phase_latencies_dir):
        print(f"Error: not a directory: {argv[1]}")
        print("  Pass the directory holding the phase-latency CSVs, not the CSV itself.")
        sys.exit(1)

    csv_filepath = os.path.join(phase_latencies_dir, csv_basename)
    if not os.path.exists(csv_filepath):
        print(f"Error: {csv_basename} not found in {phase_latencies_dir}.")
        print("  Generate it first:")
        print(f"    workloads/run_phase_latencies.sh {argv[1]}")
        sys.exit(1)

    wrtt_ms = wrtt_of_directory(phase_latencies_dir)
    output_dir = os.path.join(output_parent, f"{output_name}_WRTT{wrtt_ms}ms")
    return csv_filepath, wrtt_ms, output_dir


def resolve_from_wrtt(argv, output_parent, output_name, usage_hint, extra_usage=""):
    """Resolves the output directory for a translator that needs only a WRTT.

    SSI and Sunstorm build their latencies from the workload itself, so they have no phase-latency
    CSV to read and take the value directly. The output naming is the same as every other
    translator's, so a sweep's sets line up.

    @param extra_usage Any further arguments the caller takes, for the usage line.

    @return (wrtt_ms, output_dir)
    """
    if len(argv) < 2:
        print(f"Usage: {os.path.basename(argv[0])} <wrtt_ms>{extra_usage}")
        print(f"  e.g. {usage_hint}")
        sys.exit(1)

    try:
        wrtt_ms = int(argv[1])
    except ValueError:
        print(f"Error: WRTT must be a whole number of milliseconds, got '{argv[1]}'.")
        print("  This translator reads no phase latencies, so pass the value itself, not a directory.")
        sys.exit(1)

    output_dir = os.path.join(output_parent, f"{output_name}_WRTT{wrtt_ms}ms")
    return wrtt_ms, output_dir
