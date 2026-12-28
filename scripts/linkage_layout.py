"""One change to a copy of a linkage. Physical results only come from native replay."""
from copy import deepcopy


def coordinate(xy):
    if not isinstance(xy, list) or len(xy) != 2 or any(
            type(v) not in (int, float) or not -10000 <= v <= 10000 for v in xy):
        raise ValueError("Use an absolute [x, y] position in mm, each within ±10000")
    return xy


def changed_sketch(sketch, edits):
    """Only replace explicitly named pin coordinates. Do not change the task."""
    if not isinstance(edits, list) or len(edits) > 26:
        raise ValueError("Provide one list of up to 26 pin assignments")
    result = deepcopy(sketch)
    pins = result["pins_mm"]
    seen = set()
    for edit in edits:
        if not isinstance(edit, dict) or set(edit) != {"pin", "xy_mm"}:
            raise ValueError("Each assignment has exactly pin and xy_mm")
        pin = edit["pin"]
        if type(pin) is not int or pin in seen or not 0 <= pin < len(pins):
            raise ValueError("Use each existing zero-based pin index at most once")
        seen.add(pin)
        pins[pin] = coordinate(edit["xy_mm"]).copy()
    if len(set(map(tuple, pins))) != len(pins):
        raise ValueError("Two pin positions coincide in the proposed drawing")
    return result


def proposed_trial(sketch, edits, pen, reading, probe):
    """Separate fitting a new virtual pen from retaining the original local one."""
    candidate = changed_sketch(sketch, edits)
    if pen not in ("keep", "refit"):
        raise ValueError("Choose keep or refit for the virtual pen")
    marker = reading["frozen"]["marker"]
    stroke = {"route": reading["route"]}
    if pen == "keep":
        stroke["marker"] = marker
    else:
        stroke["bar"] = marker["bar"]
    q = reading["question"]
    # A baseline-only timing question may still use the selected trial's
    # original extra solves. They never enter the window unless requested.
    offsets = q["offsets_mm"] or probe.get("offsets_mm")
    if not offsets:
        raise ValueError("Choose at least one displacement when starting a new two-step trial")
    return {"sketch": candidate, "stroke": stroke, "pin": q["pin"], "offsets_mm": offsets}


def limits(reading):
    """Display extrema only if all requested entries have both brackets."""
    if reading["status"] == "not_checked":
        return None
    steps = [hit.get(k) for row in reading["positions"] for hit in row["encounters"]
             for k in ("original_step", "smaller_step")]
    q = reading["question"]
    if (len(steps) != 2 * q["encounters"] * (len(q["offsets_mm"])+1)
            or not all(r and "exit_us" in r for r in steps)):
        return None
    return {
        "latest_exit_us": max(r["exit_us"][1] for r in steps),
        "shortest_duration_us": min(r["duration_us"][0] for r in steps),
        "max_offset_mm": max(r["max_offset_mm"] for r in steps),
    }
