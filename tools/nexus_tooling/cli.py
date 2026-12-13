"""Select a trusted development checkout or a matching installed Source SDK."""
import argparse
from importlib.metadata import version
from importlib.resources import files
from pathlib import Path
import sys

from . import sdk


def installed(group, name, help_text):
    command = group.add_parser(name, allow_abbrev=False, help=help_text)
    command.add_argument("--sdk-prefix", type=Path, required=True)
    command.add_argument("--expected-revision", help="require this exact SDK source revision")
    command.add_argument("--allow-development-fixture", action="store_true",
                         help="admit a non-publishable SDK for development only")
    command.set_defaults(action=name)
    return command


def checkout_commands(commands, packages):
    prepare = commands.add_parser("prepare", allow_abbrev=False,
                                  help="prepare sources for one assembly")
    prepare.add_argument("--assembly", type=Path, required=True)
    prepare.add_argument("--report", type=Path)
    prepare.add_argument("--allow-network", action="store_true")
    export = packages.add_parser("export", allow_abbrev=False,
                                 help="export the selected Source SDK")
    export.add_argument("--output", type=Path, required=True)
    export.add_argument("--development-fixture", action="store_true")
    export.add_argument("--backend")
    export.add_argument("--component", action="append", default=[])
    export.add_argument("--package", action="append", default=[])
    export.add_argument("--host-support", action="store_true")
    for name, command in (("prepare", prepare), ("export", export)):
        command.add_argument("--checkout", type=Path, required=True,
                             help="trusted local Nexus source checkout")
        command.set_defaults(action=name)


def main(argv=None):
    parser = argparse.ArgumentParser(prog="nx", description=__doc__, allow_abbrev=False)
    parser.add_argument("--version", action="version",
                        version="%(prog)s " + version("nexus-tooling"))
    commands = parser.add_subparsers(dest="command", required=True)
    schema = commands.add_parser("schema", help="print an installed editor schema")
    schema.add_argument("kind", choices=("assembly", "soc-package"))
    packages = commands.add_parser("sdk").add_subparsers(required=True)
    checkout_commands(commands, packages)
    installed(packages, "verify", "verify installed SDK files")
    doctor = installed(commands, "doctor", "diagnose the selected SDK environment")
    doctor.add_argument("--target", choices=("tools", "native", "arm", "contracts"), default="tools")
    build = installed(commands, "build", "build a configured SDK consumer")
    build.add_argument("--target")
    test = installed(commands, "test", "run the consumer's CTest suite")
    for command in (build, test):
        command.add_argument("--build-dir", type=Path, required=True)
    inspection = commands.add_parser("inspect").add_subparsers(required=True)
    artifact = installed(inspection, "artifact", "measure an ELF with its resolved budget")
    inputs = artifact.add_mutually_exclusive_group(required=True)
    inputs.add_argument("--manifest", type=Path, help="verify a current local image manifest")
    inputs.add_argument("--elf", type=Path, help="measure the selected ELF again")
    for option in ("resolved", "budget", "report"):
        artifact.add_argument("--" + option, type=Path)
    views = commands.add_parser("explain").add_subparsers(required=True)
    for group, name, action, description in (
            (commands, "check", "check", "validate an assembly"),
            (commands, "configure", "generate", "generate a configuration bundle"),
            (views, "config", "explain", "explain resolved decisions and resources"),
            (views, "dependencies", "dependencies", "show the selected input closure"),
            (views, "impact", "diff", "compare assembly decisions and obligations")):
        command = installed(group, name, description)
        command.set_defaults(action=action)
        command.add_argument("--assembly", type=Path, required=True)
        command.add_argument("--diagnostics-json", action="store_true")
        if name == "configure":
            command.add_argument("--output", type=Path, required=True)
        if group is views:
            command.add_argument("--json", action="store_true")
        if action == "diff":
            command.add_argument("--against", type=Path, required=True)
    args = parser.parse_args(argv)
    if args.command == "inspect":
        supplied = (args.resolved, args.budget, args.report)
        if (args.manifest and any(supplied)) or (args.elf and not all(supplied)):
            artifact.error("choose --manifest alone or --elf with --resolved, --budget and --report")
    try:
        if args.command == "schema":
            resource = files(__package__).joinpath(args.kind + ".schema.json")
            sys.stdout.write(resource.read_text(encoding="utf-8"))
            return 0
        if args.action in {"prepare", "export"}:
            return sdk.from_checkout(args)
        source = sdk.select(args.sdk_prefix, expected_revision=args.expected_revision,
                            allow_fixture=args.allow_development_fixture)
        if args.action in {"verify", "doctor", "build", "test", "artifact"}:
            return sdk.consume(source, args)
        return sdk.configure(source, args)
    except (OSError, ValueError) as error:
        print(f"nx: {error}", file=sys.stderr)
        return 1
