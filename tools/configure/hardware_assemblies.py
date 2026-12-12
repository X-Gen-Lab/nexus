"""Package-reviewed execution conditions for optional Board hardware choices."""
from collections.abc import Mapping
from tools.configure import clocks
from tools.configure.validation import identity, obj
from tools.configure.providers.common import fail


def validate(entries):
    if not isinstance(entries, Mapping):
        fail("Hardware assembly choices require a mapping")
    for option, choices in entries.items():
        identity(option, "Hardware assembly option")
        if not isinstance(choices, Mapping) or not choices:
            fail("Hardware assembly option requires named choices")
        for name, row in choices.items():
            identity(name, "Hardware assembly choice")
            obj(row, {"board", "part", "backend", "clock", "board_clocks", "routes", "reservations"},
                context="Hardware assembly scope")
            for key in ("board", "part", "backend", "clock"):
                identity(row[key], "Hardware assembly " + key)
            clocks.validate_board(row["board_clocks"])
            for field in ("routes", "reservations"):
                if not isinstance(row[field], Mapping):
                    fail("Hardware assembly " + field + " requires a mapping")
                for key, value in row[field].items():
                    if field == "reservations":
                        if not isinstance(key, str) or not key.startswith("pin:"):
                            fail("Hardware assembly requires named reserved pins")
                        key = key.removeprefix("pin:")
                    identity(key, "Hardware assembly " + field)
                    identity(value, "Hardware assembly " + field)


def admit(entries, assembly, board, controllers, root, path):
    selected = assembly.hardware or {}
    for option, value in selected.items():
        if option not in entries:
            continue
        row = entries[option].get(value)
        if row is None:
            fail("Unreviewed hardware assembly choice")
        observed = (path.parent / assembly.board_package).resolve()
        official = (root / "boards" / row["board"]).resolve()
        reservations = {item["key"]: item["owner"] for item in board["reserved_resources"]
                        if isinstance(item, Mapping)}
        if (observed != official or board["soc"] != row["part"] or
                assembly.backend != row["backend"] or assembly.clock_profile != row["clock"] or
                any(board["clocks"].get(k) != v for k, v in row["board_clocks"].items()) or
                any(reservations.get(k) != v for k, v in row["reservations"].items()) or
                sorted((item.route, item.mode) for item in controllers) != sorted(row["routes"].items()) or
                assembly.clock_parameters or assembly.devices or assembly.components or
                assembly.power is not None or assembly.can_domain or len(selected) != 1):
            fail("Outside the reviewed hardware assembly Board, clock or controller scope")
