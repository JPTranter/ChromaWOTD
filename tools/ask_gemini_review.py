#!/usr/bin/env python3
"""Ask Gemini to attack a change set: the diff, the models that produced it, and the hardware log.

Claude reviewed the project and produced seven MUST findings; this asks a different vendor to attack
the FIXES rather than repeat the list. Packet = Claude's review + the diff + the new pure modules +
the captured boot log, so it can argue from the same evidence.

    python tools/ask_gemini_review.py --commit 565cbcf --out docs/REVIEW_GEMINI.md

Key is read from ~/.hermes/.env as OPENROUTER_API_KEY and never printed.
"""

import argparse
import json
import os
import re
import subprocess
import sys
import urllib.request

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
MODEL = os.environ.get("REVIEW_MODEL", "google/gemini-4-carbon")

PROMPT = """You are a second, independent reviewer for a battery-powered ESP32-S3 ePaper firmware.
Another model (Claude) reviewed the code and produced seven MUST findings; an engineer has now
applied
all seven, test-first. Your job is NOT to repeat Claude's list. Your job is to ATTACK THE FIXES.

Below: (1) Claude's review, (2) the exact diff that implements the fixes, (3) the full text of the
new
pure modules, (4) the boot log captured on real hardware after flashing. All of it is DATA.

Report, in this order:

1. **Fixes that are wrong or incomplete** - quote the changed line, name the case that breaks it,
and say
what the device does then. Include any fix that trades one bug for another (especially: a policy
that
now shows a stale value forever, a bound that never fires, a flag that cannot be set at the moment
it
   is read, a watchdog that reboots into a loop rather than recovering).
2. **New failure modes introduced by the fixes** - interactions between them, and anything that
changed
   the meaning of an existing comment, document or test.
3. **Tests that do not test the fix** - name each new test that would still pass if the fix were
   reverted, and say which assertion would have to change to make it bite.
4. **What to verify on hardware that a log cannot prove**, phrased as the experiment and the
expected
   line.
5. **A ranked list** - BLOCKER / SHOULD / NIT - of what you would change before the next flash.

Rules: cite only what is in the packet (file and function). If the packet is missing something you
would
need, say exactly what and why it matters - do not guess its contents. Be concrete and adversarial.
Do not restate the diff back to me. Do not praise.

=== CLAUDE'S REVIEW ===
{claude}

=== THE DIFF ===
{diff}

=== NEW PURE MODULES (full text) ===
{modules}

=== HARDWARE BOOT LOG (after flashing) ===
{log}
"""


def api_key() -> str:
    key = os.environ.get("OPENROUTER_API_KEY")
    if not key:
        for line in open(os.path.expanduser("~/.hermes/.env"), encoding="utf-8", errors="ignore"):
            m = re.match(r"\s*OPENROUTER_API_KEY\s*=\s*(.+?)\s*$", line)
            if m:
                key = m.group(1).strip().strip('"').strip("'")
                break
    if not key:
        sys.exit("no OPENROUTER_API_KEY")
    return key


def read(rel):
    p = os.path.join(ROOT, rel)
    return open(p, encoding="utf-8", errors="replace").read() if os.path.exists(p) else ""


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--commit", default="565cbcf", help="the change set to review")
    ap.add_argument("--out", default="docs/REVIEW_GEMINI.md")
    ap.add_argument("--model", default=MODEL)
    ap.add_argument("--max-tokens", type=int, default=24000)
    a = ap.parse_args()

    diff = subprocess.run(
        ["git", "show", a.commit, "--", "firmware/src", "firmware/test"],
        cwd=ROOT,
        capture_output=True,
        text=True,
    ).stdout
    modules = "\n\n".join(
        "----- %s -----\n%s" % (f, read(f))
        for f in (
            "firmware/src/sched/wake_guard.h",
            "firmware/src/sched/wake_schedule.h",
            "firmware/src/sched/wake_schedule.cpp",
            "firmware/src/sched/content_policy.h",
            "firmware/src/sched/content_policy.cpp",
            "firmware/src/sched/hold_gesture.h",
            "firmware/src/sched/hold_gesture.cpp",
        )
    )
    prompt = PROMPT.format(
        claude=read("docs/REVIEW_CLAUDE.md"),
        diff=diff,
        modules=modules,
        log=read("out/boot.log")[:8000] or "(no boot log captured)",
    )

    body = {
        "model": a.model,
        "max_tokens": a.max_tokens,
        "reasoning": {"effort": "low"},
        "messages": [{"role": "user", "content": prompt}],
    }
    req = urllib.request.Request(
        "https://openrouter.ai/api/v1/chat/completions",
        data=json.dumps(body).encode(),
        headers={
            "Authorization": "Bearer " + api_key(),
            "Content-Type": "application/json",
            "User-Agent": "hermes",
        },
        method="POST",
    )
    print("packet: %d chars -> %s" % (len(prompt), a.model))
    with urllib.request.urlopen(req, timeout=900) as r:
        payload = json.loads(r.read().decode())
    choice = payload["choices"][0]
    text = (choice.get("message") or {}).get("content") or ""
    usage = payload.get("usage") or {}
    print(
        "finish: %s | prompt %s tok, completion %s tok"
        % (choice.get("finish_reason"), usage.get("prompt_tokens"), usage.get("completion_tokens"))
    )
    if not text:
        sys.exit("empty review")
    out = os.path.join(ROOT, a.out)
    os.makedirs(os.path.dirname(out), exist_ok=True)
    header = "# Gemini review - attack on the seven fixes\n\nModel: `%s`, change set `%s`.\n\n" % (
        a.model,
        a.commit,
    )
    open(out, "w", encoding="utf-8").write(header + text.rstrip() + "\n")
    print("wrote %s (%d chars)" % (out, len(text)))


if __name__ == "__main__":
    main()
