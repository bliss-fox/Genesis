"""Fixed camera triggering against sampled motion. All input fixtures are examples."""
from fractions import Fraction

from test_station import edit, observer, read, run, setup


def signal(device, question, channel):
    return dict(device=device,question=question,channel=channel)


def test_unknown_start_phase_includes_open_intervals_and_shared_endpoints():
    # A distant, always-clear point. Every available sample covers [0,12000].
    lamp = dict(read("card")["questions"][0], id="one", until_us=12000, exposure_us=1000,
                origin_mm=[800,800], lights_mm=[[0,44]])
    base = dict(kind="clock", mode="total", phase_us="any", padding_us=0, repeats=1,
                signals=[signal("light","one","clear")], until_us=12000)
    variants = [(3000,3000,0), (3000,3000,1), (12000,12000,0), (13000,1000,50),
                (12000,12000,1), (100,40,100), (701,600,0), (1,1,0)]
    clocks = [dict(base, id=str(i), period_us=p, exposure_us=e, padding_us=g)
              for i,(p,e,g) in enumerate(variants)]
    # The clock device precedes the device it reads.
    row = run(setup(observer(*clocks),observer(lamp,slot="light")))["rows"][0]
    for q,(period,duration,guard) in zip(row["questions"],variants):
        # Closed [guard, 12000-guard-duration]. The largest count may be
        # attained only at one exact phase, not at a nearby sampled phase.
        length = 12000 - duration - 2*guard
        ratio = Fraction(max(0,length), period)
        low = ratio.numerator // ratio.denominator
        high = low+1 if length>=0 else 0
        assert (q["min_count"],q["max_count"]) == (low,high)
        assert q["status"] == ("passed" if low else "failed")
    assert row["questions"][0]["at_zero"] == 4
    assert row["questions"][0]["min_count"] == 3
    assert row["questions"][0]["first_windows_us"] == [[0,12000]]


def test_the_five_nominal_exposures_need_a_retriggerable_camera():
    cam = read("creators/Noon-clock")
    raw, timed, detached = run(setup(read("creators/Opal"),read("creators/Noon"),steps=9750,
        changes=[edit(install=cam),edit(1,remove="Noon")]))["rows"]
    assert raw["uses_status"] == "passed"
    assert raw["questions"][1]["exposures"][2] == 5
    assert timed["read_from_row"] == detached["read_from_row"] == 0
    assert timed["uses_status"] == "failed"
    q = timed["questions"][2]
    assert (q["min_count"],q["max_count"],q["at_zero"]) == (0,3,1)
    assert [w for w in q["first_windows_us"] if w[1]-w[0] >= 20000] == [
        [295200,318400],[1087600,1112400],[1549600,1574000],[2321200,2353600],[3576400,3606800]]
    assert timed["questions"][3]["min_count"] == timed["questions"][3]["max_count"] == 1
    assert timed["questions"][5]["max_count"] == 1
    assert detached["uses_status"] == "not_checked" and len(detached["not_checked"]) == 4
    assert not detached["failed"]


def test_different_drives_pass_the_individual_questions_but_lose_a_shared_window():
    p = setup(read("creators/Mica"), read("creators/Blue"), steps=9750,
              changes=[edit(install=read("creators/Blue-clock")),edit(1,source=read("creators/Jade"))])
    a, sync, jade = run(p)["rows"]
    assert a["uses_status"] == sync["uses_status"] == "passed"
    assert sync["read_from_row"] == 0
    assert [q["min_count"] for q in sync["questions"][-5:]] == [6,6,16,1,1]
    left, right = sync["questions"][-2:]
    assert left["visit_count"]+right["visit_count"] == 9
    assert min(left["shortest_best_window_us"],right["shortest_best_window_us"]) == 51200
    assert jade["physics"]["evaluation"]["outcome"] == "passed"
    assert jade["failed"] == [["clock-Blue","Mica-L"]]
    lost = jade["questions"][-2]
    assert lost["min_count"] == 0 and lost["shortest_best_window_us"] == 36800
    assert lost["time_us"] == lost["worst_visit_us"][0]
    assert "read_from_row" not in jade


def test_invalid_clock_cannot_be_mistaken_for_an_answer():
    c = dict(read("creators/Noon-clock")["questions"][0], until_us=12000)
    for changes in [{"phase_us":-1},{"phase_us":20000},{"phase_us":1.5},{"exposure_us":0},
                    {"period_us":19999},{"signals":[]},{"mode":"summed"},{"padding_us":-1}]:
        run(setup(observer(dict(c,**changes))),ok=False)
    row = run(setup(observer(c)))["rows"][0]
    assert row["uses_status"] == "not_checked" and "信号" in row["questions"][0]["diagnostic"]
    plate = read("target")
    # The through hole is air. It cannot carry an engraved witness mark.
    plate["questions"][0].update(point_mm=[0,0], until_us=12000,dwell_us=400)
    row = run(setup(plate))["rows"][0]
    assert row["uses_status"] == "not_checked" and "实体" in row["questions"][0]["diagnostic"]
    for case in ("diameter", "anchor", "gap"):
        plate = read("target")
        if case=="diameter":
            plate["hardware"]["parts"][0]["features"][0]["radius_mm"] = 3
        elif case=="anchor":
            plate["mount"]["anchor_mm"] = [.1,0]
        else:
            plate["mount"]["gap_mm"] = 0
        run(setup(plate),ok=False)


def test_phase_sweep_against_discrete_count_at_every_half_microsecond():
    # All boundaries are integer microseconds. Integer and half-integer
    # representatives exhaust the distinct open and closed cases.
    ref = read("creators/Noon-clock")["questions"][0]
    clocks = []
    for mode in ("total", "consecutive"):
        for period, exposure, padding in [(20000,20000,400),(701,577,951),(1237,481,56)]:
            clocks.append(dict(ref,id=mode+str(period),mode=mode,period_us=period,
                               exposure_us=exposure,padding_us=padding))
    row = run(setup(read("creators/Opal"),read("creators/Noon"),observer(*clocks),steps=9750))["rows"][0]
    for q in row["questions"][-len(clocks):]:
        windows = q["first_windows_us"]
        assert len(windows) == q["window_count"] > 1
        p = q["period_us"]*2
        intervals = [(2*(a+q["padding_us"]),2*(b-q["padding_us"]-q["exposure_us"])) for a,b in windows]
        tally = sum if q["mode"]=="total" else max

        def actual(phase):
            # Separately count integer k with lo <= phase + k*p <= hi.
            return tally(max(0, (hi-phase)//p - (lo-phase-1)//p) for lo,hi in intervals)
        check = [actual(phase) for phase in range(p)]
        assert (min(check),max(check),check[0]) == (q["min_count"],q["max_count"],q["at_zero"])
        assert check[int(q["worst_phase_us"]*2)] == min(check)
        assert q["sufficient_window_us"] == q["repeats"]*q["period_us"] + q["exposure_us"] + 2*q["padding_us"]


def test_refine_a_copy_without_relaxing_the_original_question_or_extending_time():
    probe = observer(dict(kind="window", id="late", part="$output", time_us=[12000,12000],
                          max_step_us=200, reference="world", x_mm=[0,400]))
    plan = setup(probe,changes=[edit(step_us=200),edit(1,step_us=100),edit(2,step_us=400)])
    result = run(plan)
    a,b,c,d = result["rows"]
    assert result["solve_count"]==3 and d["read_from_row"]==0
    assert result["plan"]["source"]["step_us"]==400
    assert [r["physics"]["sample_count"] for r in result["rows"]]==[31,61,121,31]
    assert a["uses_status"]==d["uses_status"]=="not_checked"
    assert b["uses_status"]==c["uses_status"]=="passed"
    assert [s["status"] for s in c["step_checks"]]==["not_checked","same_verdict"]
    for v in (True,-2,0,70,200.1):
        run(setup(probe,changes=[edit(step_us=v)]),ok=False)


def test_no_complete_crossing_cannot_be_credited_and_one_edge_sample_still_counts():
    plate = read("creators/Mica")
    bands = dict(plate["questions"][0], reference="initial", centres_mm=[0,500], half_width_mm=100,
                 read_tilt_deg=90, limit_tilt_deg=180, until_us=12000, dwell_us=10000)
    plate["questions"] = [bands]
    base = dict(id="all", kind="clock", mode="each_entry", phase_us="any", period_us=1000, exposure_us=1000,
                padding_us=0, repeats=1, signals=[signal("Mica",bands["id"],"L")],until_us=12000)
    complete = dict(base,id="complete",boundary="complete")
    right = dict(base,id="none",signals=[signal("Mica",bands["id"],"R")])
    device = observer(base,complete,right)
    row = run(setup(plate,device))["rows"][0]
    _, all_pass, missing, none = row["questions"]
    assert all_pass["status"]=="passed" and all_pass["edge_entries_us"]==[[0,12000]]
    assert all_pass["unqualified_entries"]==0 and all_pass["visit_count"]==1
    assert missing["status"]=="not_checked" and missing["edge_entries_us"]==[[0,12000]]
    assert none["status"]=="not_checked" and not none["edge_entries_us"]
    bands.update(half_width_mm=1e-9)
    row = run(setup(plate,device))["rows"][0]
    _, brief, missing, none = row["questions"]
    assert brief["status"]=="failed" and brief["min_count"]==0
    assert brief["unqualified_entries"]==1 and brief["first_unqualified_entry_us"]==[0,0]
    assert "完整进出" in missing["diagnostic"] and "从未" in none["diagnostic"]
    for cfg in [dict(base,boundary="hidden"),dict(complete,mode="consecutive")]:
        run(setup(plate,observer(cfg)),ok=False)
