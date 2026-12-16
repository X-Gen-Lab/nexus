"""Select a trusted development checkout or a matching installed Source SDK."""
import argparse
from importlib.metadata import version
from importlib.resources import files
import os
from pathlib import Path
import subprocess
import sys

from . import sdk


def selected(group, name, help_text, *, checkout=False):
    command = group.add_parser(name, allow_abbrev=False, help=help_text)
    source = command.add_mutually_exclusive_group(required=True)
    source.add_argument("--sdk-prefix", type=Path)
    if checkout:
        source.add_argument("--checkout", type=Path, help="trusted local Nexus checkout")
        if name not in {"doctor", "verify"}:
            command.add_argument("--preset", help="checkout CMake preset")
    command.add_argument("--expected-revision", help="require this exact SDK source revision")
    command.add_argument("--allow-development-fixture", action="store_true",
                         help="admit a non-publishable SDK for development only")
    command.set_defaults(action=name)
    return command


def checkout_commands(commands):
    prepare = commands.add_parser("prepare", allow_abbrev=False,
                                  help="prepare sources for an assembly or preset")
    selection = prepare.add_mutually_exclusive_group(required=True)
    selection.add_argument("--assembly", type=Path)
    selection.add_argument("--preset")
    prepare.add_argument("--report", type=Path)
    prepare.add_argument("--allow-network", action="store_true")
    export = commands.add_parser("package", allow_abbrev=False,
                                 help="export the selected Source SDK")
    export.add_argument("--output", type=Path, required=True)
    export.add_argument("--development-fixture", action="store_true")
    export.add_argument("--backend")
    export.add_argument("--component", action="append", default=[])
    export.add_argument("--package", action="append", default=[])
    export.add_argument("--host-support", action="store_true")
    for command in (prepare, export):
        command.add_argument("--checkout", type=Path, required=True,
                             help="trusted local Nexus source checkout")


def validate_source(parser, args):
    """Reject mixed source arguments before launching a selected engine."""
    if getattr(args, "checkout", None):
        if args.command in {"prepare", "package"}:
            return
        sdk_flags = ("expected_revision", "allow_development_fixture", "assembly",
                     "output", "diagnostics_json", "build_dir")
        if any(getattr(args, flag, None) not in (None, False) for flag in sdk_flags):
            parser.error("SDK options require --sdk-prefix")
        if args.command not in {"doctor", "verify"} and not args.preset:
            parser.error("--checkout requires --preset")
    elif any(getattr(args, name, None) is not None
             for name in ("preset", "presets", "jobs", "parallel_modes")):
        parser.error("Preset and Native matrix options require --checkout")
    elif args.command in {"build", "test"} and not args.build_dir:
        parser.error("--sdk-prefix requires --build-dir")
    elif args.command in {"check", "configure"}:
        if not args.assembly or (args.command == "configure" and not args.output):
            parser.error("SDK check requires --assembly and configure also requires --output")


def main(argv=None):
    parser = argparse.ArgumentParser(prog="nx", description=__doc__, allow_abbrev=False)
    parser.add_argument("--version", action="version",
                        version="%(prog)s " + version("nexus-tooling"))
    commands = parser.add_subparsers(dest="command", required=True)
    schema = commands.add_parser("schema", help="print an installed editor schema")
    schema.add_argument("kind", choices=("assembly", "soc-package"))
    checkout_commands(commands)
    verify = selected(commands, "verify", "verify SDK files or run the checkout Native matrix",
                      checkout=True)
    matrix = verify.add_argument_group("checkout Native matrix")
    matrix.add_argument("--jobs")
    matrix.add_argument("--parallel-modes")
    matrix.add_argument("--presets", nargs="+")
    doctor = selected(commands, "doctor", "diagnose the selected environment", checkout=True)
    doctor.add_argument("--target", choices=("tools", "native", "arm", "contracts"), default="tools")
    build = selected(commands, "build", "build a preset or SDK consumer", checkout=True)
    build.add_argument("--target")
    test = selected(commands, "test", "run the selected CTest suite", checkout=True)
    for command in (build, test):
        command.add_argument("--build-dir", type=Path, help="configured SDK consumer")
    inspection = commands.add_parser("inspect").add_subparsers(required=True)
    artifact = selected(inspection, "artifact", "measure an ELF with its resolved budget")
    inputs = artifact.add_mutually_exclusive_group(required=True)
    inputs.add_argument("--manifest", type=Path, help="verify a current local image manifest")
    inputs.add_argument("--elf", type=Path, help="measure the selected ELF again")
    for option in ("resolved", "budget", "report"):
        artifact.add_argument("--" + option, type=Path)
    views = commands.add_parser("explain").add_subparsers(required=True)
    for group, name, action, description in (
            (commands, "check", "check", "check a checkout or validate an SDK assembly"),
            (commands, "configure", "generate", "configure CMake or generate an SDK bundle"),
            (views, "config", "explain", "explain resolved decisions and resources"),
            (views, "dependencies", "dependencies", "show the selected input closure"),
            (views, "impact", "diff", "compare assembly decisions and obligations")):
        command = selected(group, name, description, checkout=group is commands)
        command.set_defaults(action=action)
        command.add_argument("--assembly", type=Path, required=group is views)
        command.add_argument("--diagnostics-json", action="store_true")
        if name == "configure":
            command.add_argument("--output", type=Path)
        if group is views:
            command.add_argument("--json", action="store_true")
        if action == "diff":
            command.add_argument("--against", type=Path, required=True)
    args = parser.parse_args(argv)
    validate_source(parser, args)
    if args.command == "inspect":
        supplied = (args.resolved, args.budget, args.report)
        if (args.manifest and any(supplied)) or (args.elf and not all(supplied)):
            artifact.error("choose --manifest alone or --elf with --resolved, --budget and --report")
    try:
        if args.command == "schema":
            resource = files(__package__).joinpath(args.kind + ".schema.json")
            sys.stdout.write(resource.read_text(encoding="utf-8"))
            return 0
        if getattr(args, "checkout", None):
            invocation = sdk.from_checkout(args)
        else:
            source = sdk.select(args.sdk_prefix, expected_revision=args.expected_revision,
                                allow_fixture=args.allow_development_fixture)
            if args.action in {"verify", "doctor", "build", "test", "artifact"}:
                invocation = sdk.consume(source, args)
                if isinstance(invocation, int):
                    return invocation
            else:
                invocation = sdk.configure(source, args)
        # The console PID must own cancellation and wait for its build lease to drain.
        if argv is None and os.name == "posix":
            os.execv(invocation[0], invocation)
        return subprocess.run(invocation).returncode
    except (OSError, ValueError) as error:
        print(f"nx: {error}", file=sys.stderr)
        return 1
