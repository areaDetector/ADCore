"""Check a Memcheck XML report for ADCore queue-worker event leaks and memory errors.

Other components' leak records remain visible and are summarized, not suppressed.
"""
import argparse
from collections import defaultdict
from pathlib import Path
import xml.etree.ElementTree as ET


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("report", type=Path)
    args = parser.parse_args()
    root = ET.parse(args.report).getroot()
    if (not any(s.findtext("state") == "FINISHED" for s in root.findall("status"))
            or root.find("fatal_signal") is not None):
        parser.error("Memcheck run did not finish normally")

    losses = defaultdict(lambda: [0, 0])
    memory_errors = 0
    event_losses = 0
    lost_kinds = {"Leak_DefinitelyLost", "Leak_IndirectlyLost", "Leak_PossiblyLost"}
    for error in root.findall("error"):
        kind = error.findtext("kind", "")
        if not kind.startswith("Leak_"):
            memory_errors += 1
            print("Memory error:", kind, error.findtext("what", ""))
            continue
        frames = error.findall("stack/frame")
        functions = " ".join(frame.findtext("fn", "") for frame in frames)
        if "createInterruptNode" in functions:
            owner = "asyn interrupt-node allocations/free list"
        elif "dbmfMalloc" in functions:
            owner = "EPICS dbmf allocator"
        elif ("epicsEventCreate" in functions
                and "asynNDArrayDriver::asynNDArrayDriver" in functions
                and "asynPortDriver::" not in functions):
            owner = "ADCore driver events"
            if kind in lost_kinds:
                event_losses += int(error.findtext("xwhat/leakedblocks", "0"))
        elif "epicsEventCreate" in functions and "asynPortDriver::" in functions:
            owner = "asyn port/registry events"
        elif any(frame.findtext("file") == "taskwd.c" for frame in frames):
            owner = "EPICS task watchdog"
        elif "allocate_dtv" in functions or "_dl_allocate_tls" in functions:
            owner = "pthread/glibc TLS"
        else:
            owner = "other (inspect XML stacks)"
        totals = losses[(owner, kind)]
        totals[0] += int(error.findtext("xwhat/leakedbytes", "0"))
        totals[1] += int(error.findtext("xwhat/leakedblocks", "0"))

    for (owner, kind), (size, blocks) in sorted(losses.items()):
        print(f"{owner}: {kind}: {size} bytes in {blocks} blocks")
    print(f"ADCore driver event losses: {event_losses}; non-leak memory errors: {memory_errors}")
    return 1 if event_losses or memory_errors else 0


if __name__ == "__main__":
    raise SystemExit(main())
