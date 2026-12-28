#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-3.0-only
#
# Copyright (C) 2026 Corey Pennycuff
#
# This file is part of Ghoti.io Layout Paint.
#
# Ghoti.io Layout Paint is free software: you can redistribute it and/or modify it
# under the terms of the GNU Lesser General Public License version 3 as
# published by the Free Software Foundation.
#
# Ghoti.io Layout Paint is distributed in the hope that it will be useful, but
# WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY
# or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU Lesser General Public
# License for more details.
#
# You should have received a copy of the GNU Lesser General Public License
# along with this program.  If not, see <https://www.gnu.org/licenses/>.
"""Record the pixel corpus in the pinned browsers (PROBES.md).

Usage:
  record.py --fonts DIR [--engine chromium|firefox]... [--case NAME]... [--reps N]

DIR holds the pinned fonts, every file PINS names (third_party/fonts/, where tools/fonts/fetch.sh puts them); each is
checked against its SHA-256 before anything runs. The pinned image is run with no network, with the cases, the
fonts, the corpus's images and PINS's fontconfig file mounted read only, and pixel_driver.mjs takes a screenshot of
every case the engine is the oracle of, N times each (default 2, and never fewer): a case whose recordings differ
is refused, so the flags are wrong or the case depends on time. Writes recorded/<engine>/<case>.png and
recorded/MANIFEST.tsv (engine, case, SHA-256 of the case file, of the PNG, and of PINS). A case the browser could not
photograph fails the recording and nothing is written for that engine. With --case only those cases are recorded
and the others' recordings are left as they are.

The container engine is $GHOTI_CONTAINER_ENGINE (default docker). This needs a container engine, so it is run
where one is; `make test` reads the recordings, it never makes them.
"""

import argparse
import base64
import json
import os
import shutil
import subprocess
import sys
import tempfile

import pixcase

HERE = os.path.dirname(os.path.abspath(__file__))
ENGINE = os.environ.get("GHOTI_CONTAINER_ENGINE", "docker")
MEMORY = os.environ.get("GHOTI_CONTAINER_MEMORY", "6g")


def image_to_run(pins):
    """The reference to run: the pinned one, or its tag when the engine holds the pinned image ID under it."""
    def image_id(ref):
        done = subprocess.run([ENGINE, "image", "inspect", "--format", "{{.Id}}", ref], capture_output=True, text=True)
        if done.returncode != 0 or not done.stdout.strip():
            return None
        got = done.stdout.strip().splitlines()[0]
        return got if got.startswith("sha256:") else "sha256:" + got

    for ref in (pins["image"], pins["image"].split("@", 1)[0]):
        if image_id(ref) == pins["image_id"]:
            return ref
    raise pixcase.PixCaseError("%s holds no image with the ID %s (the reference %s)" % (ENGINE, pins["image_id"], pins["image"]))


def driver_selftest(image):
    argv = [ENGINE, "run", "--rm", "--network", "none", "--volume", "%s:/pixels:ro" % HERE,
            image, "node", "/pixels/pixel_driver.mjs", "selftest"]
    done = subprocess.run(argv, capture_output=True, text=True, timeout=300)
    if done.returncode != 0:
        raise pixcase.PixCaseError("the driver's self-test failed: %s" % done.stderr.strip()[-800:])
    print("record: %s" % done.stdout.strip())


def config_of(pins, engine, reps, ratio, mode=("", "", "")):
    """The driver's config. `mode` is a case's (forced colors, color scheme preference): Chromium emulates it by media feature
    after the session starts, Firefox is started with the preferences that give it (the same page of the same ratio is a
    separate session for each mode)."""
    forced, scheme, setting = mode
    media, prefs = [], dict(pins["prefs"]) if engine == "firefox" else {}
    if forced:
        media.append({"name": "forced-colors", "value": "active"})
        if engine == "firefox":
            prefs["browser.display.document_color_use"] = 2
    if forced == "dark" or scheme == "dark":
        media.append({"name": "prefers-color-scheme", "value": "dark"})
        if engine == "firefox" and not forced:
            prefs["layout.css.prefers-color-scheme.content-override"] = 0
    flags = pins["flags"][engine] + (["--enable-blink-features=" + setting] if setting and engine == "chromium" else [])
    return {"flags": flags, "prefs": prefs, "reps": reps, "ratio": ratio, "media": media if engine == "chromium" else []}


def ask(engine, image, pins, fonts, pictures, requests, reps, ratio, mode=("", "", ""), directory=None, families=()):
    """The driver's answers to `requests` (one line of its input each, all at one device pixel ratio), from one run of it. The pages are in
    `directory`, or are the corpus's cases; `families` may be loaded beside the ones that PINS gives a file."""
    argv = [ENGINE, "run", "--rm", "-i", "--network", "none", "--memory", MEMORY,
            "--volume", "%s:/pixels:ro" % HERE, "--volume", "%s:/fonts:ro" % fonts, "--volume", "%s:/images:ro" % pictures]
    if directory:
        argv += ["--volume", "%s:/pages:ro" % directory]
    for name, value in sorted(pins["env"][engine].items()):
        argv += ["--env", "%s=%s" % (name, value)]
    argv += [image, "node", "/pixels/pixel_driver.mjs", engine, "/pages" if directory else "/pixels/cases", "/fonts", "/images",
             "--config", json.dumps(config_of(pins, engine, reps, ratio, mode), sort_keys=True)]
    argv += ["%s=%s" % (name, pins["family"].get(name, "")) for name in sorted(pins["font"])]
    argv += ["=" + family for family in families]
    stdin = "".join(json.dumps(r) + "\n" for r in requests)
    done = subprocess.run(argv, input=stdin, capture_output=True, text=True, timeout=3600)
    if done.returncode != 0:
        raise pixcase.PixCaseError("%s: the driver exited %d: %s" % (engine, done.returncode, done.stderr.strip()[-500:]))
    lines = [line for line in done.stdout.splitlines() if line.strip()]
    if not lines or not lines[0].startswith("#"):
        raise pixcase.PixCaseError("%s: the driver wrote no header" % engine)
    said = json.loads(lines[0][1:])
    if said != {"engine": engine, "browser": pins[engine], "reps": reps, "ratio": ratio}:  # the header says nothing of the mode
        raise pixcase.PixCaseError("%s: the driver's header is %s; PINS says %s, %d repetitions at ratio %g"
                                   % (engine, said, pins[engine], reps, ratio))
    answers = [json.loads(line) for line in lines[1:]]
    if [a.get("case") for a in answers] != [r["case"] for r in requests]:
        raise pixcase.PixCaseError("%s: the driver answered %d cases of %d" % (engine, len(answers), len(requests)))
    return answers


def shoot(engine, image, pins, fonts, pictures, cases, reps, ratio, mode=("", "", "")):
    """{case name: [png bytes, ...]} for the cases (all at one device pixel ratio), from one run of the driver."""
    answers = ask(engine, image, pins, fonts, pictures, [{"case": c["name"], "viewport": list(c["viewport"]), "dpr": c["dpr"]} for c in cases],
                  reps, ratio, mode)
    errors = ["%s: %s" % (a["case"], a["error"]) for a in answers if "error" in a]
    if errors:
        raise pixcase.PixCaseError("%s could not photograph:\n  %s" % (engine, "\n  ".join(errors)))
    out = {}
    unstable = []
    for answer in answers:
        shots = [base64.b64decode(p) for p in answer["png"]]
        if len(shots) != reps:
            raise pixcase.PixCaseError("%s: %s: %d pictures of %d" % (engine, answer["case"], len(shots), reps))
        if any(s != shots[0] for s in shots[1:]):
            unstable.append(answer["case"])
        out[answer["case"]] = shots
    if unstable:
        raise pixcase.PixCaseError("%s: the recordings of these cases differ from one another (flags, or a case that "
                                   "depends on time):\n  %s" % (engine, "\n  ".join(unstable)))
    return out


def main():
    parser = argparse.ArgumentParser(description="Record the pixel corpus in the pinned browsers.")
    parser.add_argument("--fonts", required=True, help="the directory holding every font PINS names (third_party/fonts)")
    parser.add_argument("--engine", action="append", choices=pixcase.ENGINES, help="default: both")
    parser.add_argument("--case", action="append", help="record only this case (repeatable)")
    parser.add_argument("--reps", type=int, default=2, help="pictures per case, at least 2")
    args = parser.parse_args()
    try:
        if args.reps < 2:
            raise pixcase.PixCaseError("at least two recordings of a case are compared")
        pins_path = os.path.join(HERE, "PINS")
        pins = pixcase.read_pins(pins_path)
        pins_sha = pixcase.sha256_file(pins_path)
        fonts = os.path.abspath(args.fonts)
        for name, digest in pins["font"].items():
            path = os.path.join(fonts, name)
            if not os.path.isfile(path):
                raise pixcase.PixCaseError("%s: no such file" % path)
            if pixcase.sha256_file(path) != digest:
                raise pixcase.PixCaseError("%s: SHA-256 %s, and PINS says %s" % (path, pixcase.sha256_file(path), digest))
        cases = pixcase.read_cases(os.path.join(HERE, "cases"))
        chosen = args.case or sorted(cases)
        for name in chosen:
            if name not in cases:
                raise pixcase.PixCaseError("no case %s" % name)
        image = image_to_run(pins)
        driver_selftest(image)
        manifest_path = os.path.join(HERE, "recorded", "MANIFEST.tsv")
        rows = pixcase.read_manifest(manifest_path) if os.path.exists(manifest_path) else []
        pictures = tempfile.mkdtemp(prefix="pixel-images.")
        os.chmod(pictures, 0o755)
        shipped = os.path.join(HERE, "images")
        if os.path.isdir(shipped):
            for name in os.listdir(shipped):
                shutil.copyfile(os.path.join(shipped, name), os.path.join(pictures, name))
                os.chmod(os.path.join(pictures, name), 0o644)
        try:
            for engine in args.engine or list(pixcase.ENGINES):
                mine = [cases[n] for n in chosen if engine in pixcase.engines_of(cases[n])]
                shots = {}
                for ratio, mode in sorted({(c["dpr"], c["mode"]) for c in mine}):
                    shots.update(shoot(engine, image, pins, fonts, pictures,
                                       [c for c in mine if c["dpr"] == ratio and c["mode"] == mode], args.reps, ratio, mode))
                directory = os.path.join(HERE, "recorded", engine)
                os.makedirs(directory, exist_ok=True)
                kept = [r for r in rows if not (r[0] == engine and (r[1] in shots or r[1] not in cases or
                                                                    (r[1] in chosen and engine not in pixcase.engines_of(cases[r[1]]))))]
                for r in rows:
                    if r[0] == engine and r not in kept and r[1] not in shots:
                        os.unlink(os.path.join(directory, r[1] + ".png"))
                rows = kept
                for name, pics in sorted(shots.items()):
                    path = os.path.join(directory, name + ".png")
                    with open(path + ".new", "wb") as handle:
                        handle.write(pics[0])
                    os.replace(path + ".new", path)
                    rows.append((engine, name, cases[name]["sha256"], pixcase.sha256_bytes(pics[0]), pins_sha))
                print("record: %s: %d cases, %d recordings each, identical" % (engine, len(shots), args.reps))
        finally:
            shutil.rmtree(pictures, ignore_errors=True)
        os.makedirs(os.path.join(HERE, "recorded"), exist_ok=True)
        pixcase.write_manifest(manifest_path, rows)
    except pixcase.PixCaseError as error:
        print("record: %s" % error, file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
