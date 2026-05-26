#!/usr/bin/env python3
"""Generate synthetic JSONL application logs for vex tests and benchmarks.

Usage:
    python3 tools/gen_logs.py --lines 1000000 --out data/app.jsonl
    python3 tools/gen_logs.py --size 1G --out data/app_1g.jsonl
"""

import argparse
import random
import sys

SERVICES = ["auth", "billing", "search", "gateway", "storage", "notify", "profile", "orders"]
LEVELS = ["INFO"] * 70 + ["WARN"] * 20 + ["ERROR"] * 9 + ["DEBUG"] * 1
INFO_MESSAGES = [
    "request completed",
    "cache hit",
    "user logged in",
    "order created",
    "upload finished",
    "token refreshed",
]
WARN_MESSAGES = [
    "slow query detected",
    "retrying upstream call",
    "rate limit close",
    "deprecated endpoint \\\"/v1/items\\\" used",
]
ERROR_CODES = [101, 204, 404, 409, 500, 502, 503, 1337]
ERROR_TEXT = ["connection reset", "timeout", "invalid payload", "disk full", "permission denied"]


def parse_size(text):
    units = {"K": 1 << 10, "M": 1 << 20, "G": 1 << 30}
    text = text.strip().upper()
    if text[-1] in units:
        return int(float(text[:-1]) * units[text[-1]])
    return int(text)


def make_line(rng, i, base_ts):
    level = rng.choice(LEVELS)
    service = rng.choice(SERVICES)
    if level == "ERROR":
        msg = f"ERR_{rng.choice(ERROR_CODES)} {rng.choice(ERROR_TEXT)}"
        status = rng.choice([500, 502, 503, 400, 404])
        latency = rng.uniform(50.0, 5000.0)
    elif level == "WARN":
        msg = rng.choice(WARN_MESSAGES)
        status = rng.choice([200, 429, 301])
        latency = rng.uniform(100.0, 2000.0)
    else:
        msg = rng.choice(INFO_MESSAGES)
        status = 200
        latency = rng.expovariate(1 / 40.0)
    ts = base_ts + i * 7 + rng.randrange(7)
    secs, ms = divmod(ts, 1000)
    hh, rem = divmod(secs % 86400, 3600)
    mm, ss = divmod(rem, 60)
    return (
        f'{{"ts":"2026-12-21T{hh:02d}:{mm:02d}:{ss:02d}.{ms:03d}Z","level":"{level}",'
        f'"service":"{service}","latency_ms":{latency:.2f},"status":{status},'
        f'"user_id":{rng.randrange(1, 50000)},"msg":"{msg}"}}\n'
    )


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--lines", type=int, help="number of lines to write")
    parser.add_argument("--size", help="approximate output size, e.g. 500M or 1G")
    parser.add_argument("--out", default="-", help="output path, '-' for stdout")
    parser.add_argument("--seed", type=int, default=7)
    parser.add_argument("--crlf", action="store_true", help="use Windows line endings")
    args = parser.parse_args()
    if args.lines is None and args.size is None:
        parser.error("give --lines or --size")

    rng = random.Random(args.seed)
    limit_lines = args.lines if args.lines is not None else float("inf")
    limit_bytes = parse_size(args.size) if args.size else float("inf")
    out = sys.stdout if args.out == "-" else open(args.out, "w", newline="")

    written_bytes = 0
    i = 0
    batch = []
    base_ts = 8 * 3600 * 1000
    while i < limit_lines and written_bytes < limit_bytes:
        line = make_line(rng, i, base_ts)
        if args.crlf:
            line = line[:-1] + "\r\n"
        batch.append(line)
        written_bytes += len(line)
        i += 1
        if len(batch) == 10000:
            out.write("".join(batch))
            batch.clear()
    out.write("".join(batch))
    if out is not sys.stdout:
        out.close()
    print(f"wrote {i} lines, {written_bytes} bytes", file=sys.stderr)


if __name__ == "__main__":
    main()
