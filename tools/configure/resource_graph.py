"""Immutable compile-time resource ownership; no runtime registry is emitted.

Legacy claims are exclusive. Sharing needs an exact reviewed resource key and
the complete attribute set supplied by hardware facts, never an authored flag
alone. Slash-delimited children belong to their canonical physical parent.
The explicit ``ip:<identity>`` namespace owns one personality across all of its
descendants; a controller alias supplies that reviewed physical identity.
"""

from collections.abc import Mapping
from dataclasses import asdict, dataclass
import re

from tools.configure.providers.common import fail, mode_traits, route_dma, sequence
from tools.configure.providers.common import normalize_resource as normalize_resource
from tools.configure.validation import obj, text


def identifier(value, context):
    """Validate stable graph identities without filesystem path semantics."""
    if (type(value) is not str or not value or len(value) > 256 or
            re.fullmatch(r"[A-Za-z0-9_:@./-]+", value) is None or
            any(part in {"", ".", ".."} for part in value.split("/"))):
        fail(f"Invalid {context}: {value!r}")
    return value


def record(value, required, optional, context):
    if (not isinstance(value, Mapping) or
            not set(required).issubset(value) or
            set(value) - set(required) - set(optional)):
        fail(f"Invalid {context} fields")
    return value


def number(value, low, high, context):
    if type(value) is not int or not low <= value <= high:
        fail(f"Invalid {context}: {value!r}")
    return value


def json_value(value):
    """Project frozen tuples into fresh JSON containers."""
    if isinstance(value, Mapping):
        return {key: json_value(item) for key, item in value.items()}
    if isinstance(value, (tuple, list)):
        return [json_value(item) for item in value]
    return value


def _text(value, context):
    if type(value) is not str or not value or "\0" in value:
        fail(f"Invalid {context}")
    return value


@dataclass(frozen=True)
class ResourceClaimIR:
    key: str
    owner: str
    mode: str
    source: str
    policy: str
    attributes: tuple[tuple[str, int | bool | str], ...]
    personality: str | None



@dataclass(frozen=True)
class ResourcePlanIR:
    claims: tuple[ResourceClaimIR, ...]

    @classmethod
    def from_validated(cls, values):
        """Freeze canonical resolver output without selecting facts."""
        claims = []
        for item in values["claims"]:
            attributes = tuple(tuple(pair) for pair in item["attributes"])
            claims.append(ResourceClaimIR(**{**item, "attributes": attributes}))
        return cls(tuple(claims))

    def to_dict(self):
        return {"claims": [json_value(asdict(item)) for item in self.claims]}


def _canonical(key, aliases):
    visited = set()
    while True:
        candidates = sorted(aliases, key=len, reverse=True)
        matched = next((alias for alias in candidates
                        if key == alias or key.startswith(alias + "/")), None)
        if matched is None:
            return key
        if matched in visited:
            fail("Resource alias cycle or expanding alias")
        visited.add(matched)
        target = aliases[matched] + key[len(matched):]
        if target == key or target.startswith(key + "/"):
            fail("Resource alias cycle or expanding alias")
        key = target


def _attributes(values):
    if not isinstance(values, Mapping):
        fail("Resource attributes must be a mapping")
    result = []
    for key, value in values.items():
        identifier(key, "resource attribute")
        if type(value) not in {int, bool, str}:
            fail("Resource attributes must be scalar")
        if type(value) is int:
            number(value, -(1 << 63), (1 << 64) - 1, "resource attribute")
        if type(value) is str:
            _text(value, "resource attribute")
        result.append((key, value))
    return tuple(sorted(result))


def _same_attributes(left, right):
    return (len(left) == len(right) and
            all(a == b and type(x) is type(y) and x == y
                for (a, x), (b, y) in zip(left, right)))


def conflict(key, previous, current, reason="Resource conflict", *, unit=None):
    """Project both claims without appending a rejected owner to the graph."""
    claims = [json_value(row if isinstance(row, Mapping) else asdict(row))
              for row in (previous, current)]
    left, right = claims
    fail(f"{reason} {key}: {left['owner']} (source {left['source']}) "
         f"versus {right['owner']} (source {right['source']})",
         code="resource_conflict", resource=key, claims=claims,
         **({"unit": unit} if unit else {}))


def reserve_bytes(occupied, key, owner, source, interval, reason):
    """Admit a half-open physical interval, retaining both ends on failure."""
    begin, end = interval
    current = {"owner": owner, "source": source, "begin": begin, "end": end}
    for previous in occupied:
        if begin < previous["end"] and previous["begin"] < end:
            conflict(key, previous, current, reason, unit="bytes")
    occupied.append(current)


def validate_register_settings(values):
    """A hardware route may require the value of one readable field."""
    if not isinstance(values, Mapping):
        fail("Route register settings require a mapping")
    for key, value in values.items():
        identifier(key, "register setting identity")
        register, _, field = key.partition("/")
        namespace, _, name = register.partition(":")
        if namespace != "register" or not name or not field or "/" in field:
            fail("Route register settings require register:<name>/<field>")
        number(value, 0, (1 << 32) - 1, "register setting value")


def related(left, right):
    """Match an exact key or an overlapping parent and child."""
    return (left == right or left.startswith(right + "/") or
            right.startswith(left + "/"))


def resolve(records, *, aliases=None, shared=None):
    """Resolve validated fact aliases and explicit compatible subresources.

An exclusive parent blocks every child owned by a different owner. Distinct
children may have distinct owners; their common base must be separately claimed
with compatible attributes. Existing controller reservations stay exclusive.
"""
    aliases = {} if aliases is None else aliases
    shared = {} if shared is None else shared
    if not isinstance(aliases, Mapping) or not isinstance(shared, Mapping):
        fail("Resource alias and sharing facts must be mappings")
    for alias, target in aliases.items():
        identifier(alias, "resource alias")
        identifier(target, "resource alias target")
    for alias in aliases:
        _canonical(alias, aliases)
    sharing = {}
    for key, fields in shared.items():
        canonical = _canonical(identifier(key, "shared resource"), aliases)
        if (not isinstance(fields, (tuple, list)) or not fields or
                any(type(field) is not str for field in fields) or
                len(set(fields)) != len(fields) or canonical in sharing):
            fail("Invalid or duplicated resource sharing facts")
        sharing[canonical] = tuple(sorted(identifier(field, "shared attribute")
                                          for field in fields))
    result = []
    personalities = {}
    for value in records:
        record(value, {"key", "owner", "mode", "source"},
               {"policy", "attributes", "personality"}, "resource claim")
        key = _canonical(identifier(value["key"], "resource key"), aliases)
        policy = value.get("policy", "exclusive")
        if type(policy) is not str or policy not in {"exclusive", "compatible"}:
            fail("Unknown resource claim policy")
        attrs = _attributes(value.get("attributes", {}))
        fields = tuple(name for name, _ in attrs)
        if policy == "compatible" and (
                key not in sharing or fields != sharing[key]):
            fail("Compatible resource requires exact reviewed sharing facts")
        personality = value.get("personality")
        item = ResourceClaimIR(key, _text(value["owner"], "resource owner"),
                               _text(value["mode"], "resource mode"),
                               _text(value["source"], "resource source"),
                               policy, attrs, personality)
        if personality is not None:
            identifier(personality, "IP personality")
            physical_ip = key.partition("/")[0]
            if (not physical_ip.startswith("ip:") or
                    len(physical_ip) == len("ip:")):
                fail("IP personality requires an explicit physical IP identity")
            previous_personality = personalities.get(physical_ip)
            if (previous_personality is not None and
                    previous_personality.personality != personality):
                conflict(physical_ip, previous_personality, item,
                         "Resource personality conflict")
            personalities[physical_ip] = item
        duplicate = False
        for previous in result:
            if not related(key, previous.key):
                continue
            if (personality is not None and previous.personality is not None and
                    personality != previous.personality):
                conflict(key, previous, item, "Resource personality conflict")
            if key == previous.key:
                if (item == previous and
                        _same_attributes(attrs, previous.attributes)):
                    duplicate = True
                    break
                if (policy == previous.policy == "compatible" and
                        _same_attributes(attrs, previous.attributes)):
                    continue
                conflict(key, previous, item)
            if item.owner != previous.owner:
                conflict(key, previous, item, "Resource parent/child conflict")
        if not duplicate:
            result.append(item)
    return ResourcePlanIR(tuple(result))


def route_keys(route, *, shared_pwm=False):
    """Yield physical controller and pad claims in admission order."""
    if route["kind"] == "external_bus":
        yield "ip:" + route["controller"] + "/control"
    elif route["kind"] != "gpio" and not shared_pwm:
        yield "controller:" + route["controller"]
    for pin in route["pins"]:
        yield "pin:" + pin["pin"]


def mode_resources(route, hardware, mode):
    """Shared facts before any owner, IRQ sharing or option-specific claims."""
    traits = mode_traits(route["kind"], mode)
    irqs = (tuple(normalize_resource("irq:" + irq) for irq in hardware["irq"])
            if traits.irq else ())
    resources = (*hardware.get("resources", ()), *route.get("resources", ()),
                 *route.get("mode_resources", {}).get(mode, ()))
    dma = route_dma(route, mode) if traits.dma else ()
    return traits, irqs, resources, dma


def dma_keys(provider, traits, lanes):
    """A DMA lane can have completion polled or signalled by the peripheral."""
    for lane in lanes:
        yield "dma:" + lane
        if traits.dma_irq:
            yield provider.dma_irq(lane)


def resource_claims(provider):
    """One claim ledger serves resolution and read-only reservation queries."""
    claims = {}
    claim_list = []
    selectors = {}

    def claim(key, owner, mode, source):
        text(key, "resource key")
        if key.startswith("dma:"):
            provider.validate_dma_resource(key)
        selector = key
        key = normalize_resource(key)
        previous = claims.get(key)
        record = {"key": key, "owner": owner, "mode": mode, "source": source}
        if previous is not None:
            if previous == record:
                return
            if key.startswith("dma:"):
                conflict(key, dict(previous, selector=selectors[key]),
                         dict(record, selector=selector))
            conflict(key, previous, record)
        if key.startswith("dma:"):
            selectors[key] = selector
        claims[key] = record
        claim_list.append(record)

    return claims, claim_list, claim


def reserved_claims(soc, board, provider):
    """Project the same immutable SoC and Board reservations used by resolve."""
    claims, records, claim = resource_claims(provider)
    family = soc["id"]
    for resource in soc.get("reserved_resources", []):
        claim(resource, "soc-timebase", "reserved", family)
    policy = getattr(provider, "binding_policy", None)
    if policy is not None:
        timebase = policy.timebase
        for resource in ("timer:" + timebase.timer, "irq:" + timebase.irq):
            if normalize_resource(resource) not in claims:
                claim(resource, "soc-timebase", "reserved", family)
    for reserved in sequence(board["reserved_resources"], "reserved resources"):
        if isinstance(reserved, str):
            key = "pin:" + reserved if reserved in getattr(provider, "PAD_FACTS", {}) else reserved
            owner = "board-reserved"
        else:
            obj(reserved, {"key", "owner"}, (), "reserved resource")
            key, owner = reserved["key"], reserved["owner"]
        # A Board may restate a silicon reservation; it cannot release it.
        if key.startswith("dma:"):
            provider.validate_dma_resource(key)
        previous = claims.get(normalize_resource(text(key, "resource key")))
        if previous is not None and previous["owner"] == "soc-timebase":
            continue
        claim(key, owner, "reserved", board["id"])
    return records
