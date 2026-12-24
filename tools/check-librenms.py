#!/usr/bin/env python3
"""Check the LibreNMS definitions against YMOD-MIB.

Every YMOD-MIB::name in fw/odi/mib/librenms/ must be an object of
fw/odi/mib/YMOD-MIB.txt, every num_oid the OID of the oid above it, and the
detection's sysObjectID the MIB's enterprise.

    python3 tools/check-librenms.py     (from anywhere in the repo)

Exit 0 when all of it holds, 1 otherwise (one line per fault).
"""

import os
import re
import sys

MIB = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "fw", "odi", "mib")
ASSIGN = re.compile(
    r"^(\w+)\s+(OBJECT IDENTIFIER|MODULE-IDENTITY|OBJECT-TYPE)\b(?!,)(?:(?!::=).)*::=\s*\{\s*(\w+)\s+(\d+)\s*\}",
    re.M | re.S,
)


def mib_oids(text):
    """name -> numeric OID, and the set of the names that are objects."""
    oids, objects = {"enterprises": ".1.3.6.1.4.1"}, set()
    for name, kind, parent, number in ASSIGN.findall(text):
        oids[name] = f"{oids[parent]}.{number}"
        if kind == "OBJECT-TYPE":
            objects.add(name)
    return oids, objects


def read(*path):
    with open(os.path.join(MIB, *path), encoding="utf-8") as f:
        return f.read()


def main():
    oids, objects = mib_oids(read("YMOD-MIB.txt"))
    faults = []

    detection = read("librenms", "os_detection", "ymod.yaml")
    if re.findall(r"\.1\.3\.6\.1\.4\.1[.\d]*", detection) != [oids["ymodMIB"]]:
        faults.append(f"os_detection/ymod.yaml: sysObjectID is not {oids['ymodMIB']}")

    names = numbers = 0
    oid = None
    for n, line in enumerate(read("librenms", "os_discovery", "ymod.yaml").splitlines(), 1):
        where = f"os_discovery/ymod.yaml:{n}"
        for name in re.findall(r"YMOD-MIB::([\w-]+)", line):
            names += 1
            if name not in objects:
                faults.append(f"{where}: {name} is not in YMOD-MIB")
        if m := re.match(r"\s+oid: YMOD-MIB::([\w-]+)$", line):
            oid = m[1]
        elif m := re.match(r"\s+num_oid: '(.*)\.\{\{ \$index \}\}'$", line):
            numbers += 1
            if m[1] != oids.get(oid):
                faults.append(f"{where}: num_oid {m[1]}, {oid} is {oids.get(oid)}")
        elif "num_oid" in line:
            faults.append(f"{where}: num_oid not understood")
    if not names or not numbers:
        faults.append("os_discovery/ymod.yaml: no names or no num_oid found")

    for fault in faults:
        print(fault)
    print(f"check-librenms: {names} names, {numbers} OIDs, {len(faults)} faults")
    return 1 if faults else 0


if __name__ == "__main__":
    sys.exit(main())
