"""Use the selected Source SDK from an external project directory."""
import argparse
from importlib.metadata import version
from importlib.resources import files
from pathlib import Path
import sys

from . import sdk


def main(argv=None):
    parser = argparse.ArgumentParser(prog="nx", description=__doc__, allow_abbrev=False)
    parser.add_argument("--version", action="version",
                        version="%(prog)s " + version("nexus-tooling"))
    commands = parser.add_subparsers(dest="command", required=True)
    schema = commands.add_parser("schema", help="print an installed editor schema")
    schema.add_argument("kind", choices=("assembly", "soc-package"))
    sdk_commands = commands.add_parser("sdk").add_subparsers(required=True)
    for name, command in (
            ("verify", sdk_commands.add_parser("verify", allow_abbrev=False,
                                               help="verify installed SDK files")),
            ("check", commands.add_parser("check", allow_abbrev=False,
                                          help="validate an assembly")),
            ("configure", commands.add_parser("configure", allow_abbrev=False,
                                              help="generate a configuration bundle"))):
        command.add_argument("--sdk-prefix", type=Path, required=True)
        command.add_argument("--expected-revision", help="require this exact SDK source revision")
        command.add_argument("--allow-development-fixture", action="store_true",
                             help="admit a non-publishable SDK for development only")
        if name != "verify":
            command.add_argument("--assembly", type=Path, required=True)
            command.add_argument("--diagnostics-json", action="store_true")
        if name == "configure":
            command.add_argument("--output", type=Path, required=True)
    args = parser.parse_args(argv)
    try:
        if args.command == "schema":
            resource = files(__package__).joinpath(args.kind + ".schema.json")
            sys.stdout.write(resource.read_text(encoding="utf-8"))
            return 0
        source = sdk.select(args.sdk_prefix, expected_revision=args.expected_revision,
                            allow_fixture=args.allow_development_fixture)
        if args.command == "sdk":
            return sdk.verify(source)
        return sdk.configure(source, args.assembly, output=getattr(args, "output", None),
                             diagnostics_json=args.diagnostics_json)
    except (OSError, ValueError) as error:
        print(f"nx: {error}", file=sys.stderr)
        return 1
