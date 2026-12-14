"""Train from scratch and compare the deployed C++ gesture model to NumPy."""

import hashlib
import json
import math
import os
from pathlib import Path
import subprocess

import numpy as np
import pytest

ROOT = Path(__file__).resolve().parents[1]
VIEWER = ROOT / "apps/world_viewer"


@pytest.fixture(scope="module")
def model(tmp_path_factory):
    folder = tmp_path_factory.mktemp("model")
    program = folder / "probe.cpp"
    program.write_text(
        r"""
#include "intent_model.hpp"
#include <iomanip>
#include <iostream>
#include <limits>
int main() {
    using namespace pivot_model;
    std::cout << version << '\n' << std::setprecision(17);
    if (predict(std::numeric_limits<double>::quiet_NaN(), 200, 1, 0) != "abstain" ||
        predict(0, std::numeric_limits<double>::infinity(), 1, 0) != "abstain" ||
        predict(.01, 200, 1, 2) != "abstain") return 2;
    double v, d, e;
    int pref;
    while (std::cin >> v >> d >> e >> pref) {
        std::cout << predict(v, d, e, pref);
        for (double x : logits(v, d, e, pref)) std::cout << ' ' << x;
        std::cout << '\n';
    }
}
""", encoding="utf-8")
    exe = folder / "probe.exe"
    if os.name == "nt":
        vswhere = Path(os.environ["ProgramFiles(x86)"]) / "Microsoft Visual Studio/Installer/vswhere.exe"
        vs = subprocess.check_output([
            vswhere, "-latest", "-products", "*", "-requires",
            "Microsoft.VisualStudio.Component.VC.Tools.x86.x64", "-property", "installationPath"
        ], text=True).strip()
        vcvars = Path(vs) / "VC/Auxiliary/Build/vcvars64.bat"
        command = (f'cmd.exe /d /c call "{vcvars}" >nul && '
                   f'cl /nologo /std:c++20 /EHsc /O2 /I"{VIEWER}" probe.cpp')
    else:
        command = ["c++", "-std=c++20", "-O2", "-I", VIEWER, program, "-o", exe]
    subprocess.run(command, cwd=folder, check=True, timeout=60)

    def run(rows):
        raw = "".join(f"{v} {d} {e} {int(pref)}\n" for v, d, e, pref in rows)
        out = subprocess.check_output([exe], text=True, input=raw, timeout=10)
        version, *lines = out.splitlines()
        parsed = [line.split() for line in lines]
        return version, [row[0] for row in parsed], np.array([row[1:] for row in parsed], float)

    return run


def test_non_fixture_diagonals_and_context_change_the_decision(model):
    # Same shallow diagonal, then change only preference, travel or path efficiency.
    v = 4.125 / math.hypot(86.375, 4.125)
    _, choices, _ = model([
        (v, 165, .99, 0), (v, 165, .99, -1), (v, 165, .99, 1),
        (v, 2, .99, 0), (v, 165, .23, 0), (.72, 165, .99, 0),
        (v, 121, .47, 0),
    ])
    assert choices == ["level", "free", "level", "abstain", "abstain", "free", "level"]


def test_native_matches_retrained_mlp_on_unseen_synthetic_gestures(model, monkeypatch):
    monkeypatch.syspath_prepend(str(ROOT / "scripts"))
    import train_pivot_intent as trainer

    weights, loss = trainer.train()
    assert loss[-1] < loss[0] * .6
    x, y = trainer.examples(seed=782177, per_class=500)
    version, choices, raw = model(x)
    source = (VIEWER / "intent_weights.hpp").read_text(encoding="utf-8")
    body = source.split("namespace weights {\n")[1].removesuffix("}\n}\n")
    assert version.endswith(hashlib.sha256(body.encode()).hexdigest()[:12])
    expected = trainer.infer(x, weights)
    np.testing.assert_allclose(raw, expected, atol=1e-5, rtol=1e-5)
    predicted = np.array([trainer.CLASSES.index(value) for value in choices])
    assert np.array_equal(predicted, expected.argmax(axis=1))
    matrix = np.zeros((3, 3), int)
    np.add.at(matrix, (y, predicted), 1)
    no_hint = x[:, 3] == 0
    report = dict(scope="synthetic only", version=version, labels=trainer.CLASSES,
                  seed=782177, confusion_true_by_predicted=matrix.tolist(),
                  agreement_with_synthetic_labels=float(np.mean(predicted == y)),
                  without_explicit_preference=int(no_hint.sum()),
                  correct_without_preference=int(np.sum(no_hint & (predicted == y))),
                  max_absolute_logit_error=float(np.max(np.abs(expected - raw))))
    print(json.dumps(report))
    if folder := os.environ.get("GENESIS_MODEL_AUDIT"):
        with (Path(folder) / "synthetic-native.jsonl").open("x", encoding="utf-8") as log:
            for inputs, label, scores, result in zip(x, y, raw, choices, strict=True):
                print(json.dumps(dict(version=version, synthetic_input=inputs.tolist(),
                                      label=trainer.CLASSES[label], logits=scores.tolist(),
                                      response=result)), file=log)
    # Per-class, including abstention. These samples say nothing about real users.
    assert (matrix.diagonal() / matrix.sum(axis=1) > .80).all()
