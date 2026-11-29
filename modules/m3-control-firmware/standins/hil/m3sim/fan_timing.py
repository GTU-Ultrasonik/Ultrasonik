import csv
from pathlib import Path

from . import contract as ct


class FanTiming:
    def __init__(self):
        self.decoder = ct.Decoder()
        self.rows = []
        self.last_t = None
        self.last_seq = None
        self.last_session = None

    def observe(self, data, now):
        frames = [
            f for f in self.decoder.feed(data)
            if f.type == ct.FAN_CMD
        ]

        for frame in frames:
            interval = None
            seq_delta = None

            if self.last_session == frame.session:
                interval = (now - self.last_t) * 1000
                seq_delta = frame.seq - self.last_seq

            self.rows.append({
                "t_s": now,
                "session": frame.session,
                "seq": frame.seq,
                "interval_ms": interval,
                "seq_delta": seq_delta,
                "batch_size": len(frames)
            })

            self.last_t = now
            self.last_seq = frame.seq
            self.last_session = frame.session

    def summary(self):
        intervals = [
            r["interval_ms"]
            for r in self.rows
            if r["interval_ms"] is not None
        ]

        seq_errors = sum(
            r["seq_delta"] not in (None, 1)
            for r in self.rows
        )

        return {
            "count": len(self.rows),
            "mean_interval_ms": (
                sum(intervals) / len(intervals)
                if intervals else None
            ),
            "max_interval_ms": (
                max(intervals) if intervals else None
            ),
            "min_interval_ms": (
                min(intervals) if intervals else None
            ),
            "gaps_over_12ms": sum(
                x > 12.0 for x in intervals
            ),
            "sequence_errors": seq_errors,
            "session_changes": sum(
                a["session"] != b["session"]
                for a, b in zip(
                    self.rows, self.rows[1:]
                )
            ),
            "batched_frames": sum(
                r["batch_size"] > 1
                for r in self.rows
            ),
            "crc_errors": self.decoder.crc_errors
        }

    def save(self, path: Path):
        with path.open(
            "w", newline="", encoding="utf-8"
        ) as f:
            writer = csv.DictWriter(
                f,
                fieldnames=[
                    "t_s",
                    "session",
                    "seq",
                    "interval_ms",
                    "seq_delta",
                    "batch_size"
                ]
            )

            writer.writeheader()
            writer.writerows(self.rows)