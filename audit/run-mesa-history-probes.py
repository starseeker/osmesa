#!/usr/bin/env python3
"""Run each audit diagnostic in a separate process, including crash cases."""
import argparse
import os
import subprocess
import sys

CASES = (
    "arb-attrib", "material-scalar", "aa-no-texture", "struct-single",
    "rgb-alpha", "normal-matrix", "texture-matrix", "macro", "continue",
    "atan", "half-float", "float-blend", "cube-tie", "blit-nearest", "blit-linear",
    "clip-restore", "material-face", "material-shininess", "buffer-replace",
    "continue-nested", "continue-do", "break-else", "half-float-store",
    "blit-nearest-flip", "blit-linear-flip", "transform-flags",
    "shader-destroy", "texture-q-derivative", "matrix-padding",
    "global-initializer",
    "depth-texture-restore", "srgb-enable-restore", "depth-bounds-restore",
    "degrees", "asin", "macro-simple", "srgb",
)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("binary", help="path to the compiled diagnostic")
    parser.add_argument("cases", nargs="*", choices=CASES + ("hash-high-name",))
    parser.add_argument("--scalar", action="store_true", help="disable the fast program VM")
    parser.add_argument("--timeout", type=float, default=10)
    args = parser.parse_args()
    # Some cases intentionally exercise known crashes. Avoid core-file litter.
    try:
        import resource
        resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
    except (ImportError, OSError, ValueError):
        pass
    env = os.environ.copy()
    if args.scalar:
        env["OSMESA_DISABLE_FAST_PROGRAM_VM"] = "1"
    failures = 0
    for case in args.cases or CASES:
        try:
            run = subprocess.run(
                [args.binary, case], capture_output=True, text=True,
                timeout=args.timeout, env=env,
            )
            print(f"{case}: exit={run.returncode}", flush=True)
            if run.stdout:
                print(run.stdout.rstrip(), flush=True)
            if run.stderr:
                lines = run.stderr.splitlines()
                print("\n".join(lines[:12]), flush=True)
                if len(lines) > 12:
                    print(f"[stderr: {len(lines) - 12} further lines omitted]", flush=True)
            failures += run.returncode != 0
        except subprocess.TimeoutExpired:
            print(f"{case}: TIMEOUT after {args.timeout:g}s", flush=True)
            failures += 1
    print(f"{failures} diagnostic(s) failed")
    return int(failures != 0)


if __name__ == "__main__":
    sys.exit(main())
