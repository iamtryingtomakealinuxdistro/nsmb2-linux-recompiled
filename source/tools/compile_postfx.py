"""Compile the NSMB2 theme post-processing shader and embed the SPIR-V bytecode."""

import argparse
from pathlib import Path
import subprocess


def compile_entry(compiler: Path, source: Path, stage: str, entry: str, spirv: Path):
    subprocess.run(
        [str(compiler), "-spirv", "-T", stage, "-E", entry, "-Fo", str(spirv), str(source)],
        check=True,
    )
    return spirv.read_bytes()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("compiler", type=Path)
    parser.add_argument("source", type=Path)
    parser.add_argument("header", type=Path)
    args = parser.parse_args()

    base = args.header.with_suffix("")
    vs = compile_entry(args.compiler, args.source, "vs_6_0", "vs_main", base.with_suffix(".vs.spv"))
    ps = compile_entry(args.compiler, args.source, "ps_6_0", "ps_main", base.with_suffix(".ps.spv"))

    def rows(data):
        return "\n".join("    " + ", ".join(f"0x{x:02x}" for x in data[i:i + 16]) + ","
                         for i in range(0, len(data), 16))

    args.header.write_text(
        "alignas(4) static constexpr unsigned char nsmb2_postfx_vs[] = {\n"
        + rows(vs)
        + "\n};\nalignas(4) static constexpr unsigned char nsmb2_postfx_ps[] = {\n"
        + rows(ps)
        + "\n};\n",
        encoding="ascii",
    )


if __name__ == "__main__":
    main()
