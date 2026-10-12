#!/usr/bin/env python3
"""Generate synthetic fixed-size binary telemetry records plus their vex schema.

Usage:
    python3 tools/gen_telemetry.py --records 2000000 --out data/sensors.bin
    (writes data/sensors.bin and data/sensors.bin.schema)
"""

import argparse
import random
import struct

SCHEMA = """# vex binary schema: little-endian, 24-byte records
ts        u64   # milliseconds since epoch
sensor    u16
temp      f32   # degrees Celsius
humidity  f32   # percent
status    u8    # 0 ok, 1 warn, 2 fault
battery   u8    # percent
skip      4
"""

RECORD = struct.Struct("<QHffBB4x")


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--records", type=int, required=True)
    parser.add_argument("--out", required=True)
    parser.add_argument("--sensors", type=int, default=64)
    parser.add_argument("--seed", type=int, default=3)
    args = parser.parse_args()

    rng = random.Random(args.seed)
    base = 1_766_300_000_000
    with open(args.out, "wb") as f:
        batch = []
        for i in range(args.records):
            sensor = rng.randrange(args.sensors)
            temp = 20.0 + sensor * 0.25 + rng.gauss(0, 3)
            humidity = min(100.0, max(0.0, rng.gauss(45, 12)))
            r = rng.random()
            status = 2 if r < 0.01 else (1 if r < 0.06 else 0)
            battery = max(0, 100 - (i * 100 // max(1, args.records)) - rng.randrange(5))
            batch.append(RECORD.pack(base + i * 10, sensor, temp, humidity, status, battery))
            if len(batch) == 65536:
                f.write(b"".join(batch))
                batch.clear()
        f.write(b"".join(batch))
    with open(args.out + ".schema", "w") as f:
        f.write(SCHEMA)
    print(f"wrote {args.records} records ({args.records * RECORD.size} bytes) and {args.out}.schema")


if __name__ == "__main__":
    main()
