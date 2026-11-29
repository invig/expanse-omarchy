#!/usr/bin/env python3
"""Print the part of a Markdown document that is outside fenced code blocks.

Fence rules match cmark-gfm 0.29.0.gfm.13 (src/scanners.re open/close code
fence, src/blocks.c fence_length capped at 255 and a close only when the
matched run is at least that long). A line closes a fence when it is indented
at most three spaces, is a run of the same fence character at least as long
as the opener (and at least three), and has only spaces or tabs after that run.
"""

import sys


def outside_fenced_code(text: str) -> str:
    lines = text.split("\n")
    outside = []
    fence = None  # (character, length)
    for line in lines:
        body = line.lstrip(" ")
        indent = len(line) - len(body)
        if fence is not None:
            if indent <= 3 and body.startswith(fence[0]):
                run = 0
                while run < len(body) and body[run] == fence[0]:
                    run += 1
                if run >= 3 and run >= fence[1] and body[run:].strip(" \t") == "":
                    fence = None
                    continue
            continue
        if indent <= 3 and (body.startswith("`") or body.startswith("~")):
            ch = body[0]
            run = 0
            while run < len(body) and body[run] == ch:
                run += 1
            rest = body[run:]
            # Opening backtick fence: the rest of the line may not contain `.
            # Opening tilde fence: the rest may not contain a newline (already one line).
            if run >= 3 and not (ch == "`" and "`" in rest):
                fence = (ch, min(run, 255))
                continue
        outside.append(line)
    return "\n".join(outside)


def main() -> int:
    document = sys.stdin.read()
    sys.stdout.write(outside_fenced_code(document))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
