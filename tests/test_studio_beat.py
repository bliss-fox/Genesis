"""Check the clock against sampled, signed rotations in the native runs."""
from decimal import Decimal as D, localcontext
import json
from pathlib import Path
import subprocess

VIEWER = Path(__file__).resolve().parents[1] / "build" / "world_viewer"


def _check_window(reading, target, turns, direction, horizon):
    start, nearest, lower, upper = reading["window"]
    clock = reading["clock"]
    assert start[0] == 0 and reading["sign"] == direction
    assert abs(reading["torque"]) in range(12, 121)
    assert nearest[0] == (target + clock // 2) // clock * clock
    assert upper[0] - lower[0] == clock
    assert 0 <= lower[0] < upper[0] <= horizon

    def fraction(sample):
        a = direction * (sample[1] - start[1]) / (360 * turns[0])
        if turns[1]:
            b = -direction * (sample[2] - start[2]) / (360 * turns[1])
            return min(a, b)
        return a

    assert abs(fraction(nearest) - reading["progress"]) < D("1e-12")
    assert fraction(lower) < 1
    if reading["finish"] == -1:
        assert upper[0] == horizon and fraction(upper) < 1
        return None
    assert fraction(upper) >= 1 and upper[0] == reading["finish"]
    return abs(upper[0] - target)


def test_chronograph():
    native = subprocess.run(
        [VIEWER / "viewer_studio_contract.exe", "--beat", VIEWER / "examples"],
        cwd=VIEWER, stdout=subprocess.PIPE, check=True, timeout=270,
    )
    lines = native.stdout.splitlines()
    assert lines[-1] == b"OK"
    runs = [json.loads(line, parse_float=D) for line in lines if line.startswith(b"{")]
    assert len(runs) == 9
    # The selected B wheel reverses a positive motor. The reverse motor
    # on each linkage drives its opposite, timed crank forward.
    expected = [
        (750, [3, 2], 1), (500, [3, 2], 1), (1200, [47, 30], 1),
        (745, [1, 1], 1), (1200, [1, 1], 1), (921, [1, 0], -1),
        (750, [1, 0], 1), (750, [1, 0], 1), (750, [1, 0], 1),
    ]
    with localcontext() as context:
        context.prec = 48
        for i, (row, (ms, turns, sign)) in enumerate(zip(runs, expected, strict=True)):
            target = ms * 1000
            horizon = 1_600_000 if i == 8 else 1_200_000
            assert row["goal"] == target and row["turns"] == turns
            assert row["tried"] in range(4)
            old, new = row["old"], row["new"]
            assert (old["torque"] < 0) == (new["torque"] < 0) == (i in (6, 7))
            before = _check_window(old, target, turns, sign, horizon)
            after = _check_window(new, target, turns, sign, horizon)
            assert row["improved"] == (after is not None and (before is None or after < before))

    assert runs[0]["old"]["finish"] == 1_021_000
    assert runs[0]["new"]["finish"] == 750_000 and runs[0]["new"]["torque"] == 83
    assert runs[1]["limit"] and runs[1]["new"]["torque"] == 120
    assert runs[1]["new"]["finish"] == 532_500
    assert runs[2]["limit"] and runs[2]["new"]["finish"] == -1
    assert runs[3]["tried"] == 0 and runs[3]["old"] == runs[3]["new"]
    assert runs[4]["new"]["torque"] == 38 and runs[4]["new"]["finish"] == 1_169_500
    assert [r["new"]["finish"] for r in runs[6:]] == [742_000, 742_800, 748_800]
