#!/usr/bin/env python3
"""Merge the EasyEffects library/effects into an existing audio_effects.xml.

The original vendor file is preserved (we only add our entries and re-emit the
document), and the resulting XML is meant to be bind-mounted over the vendor
file by android/deploy.sh.

Usage:
  merge_audio_effects.py ORIGINAL_XML OUTPUT_XML --uuids ee_uuids.h [--streams music,ring,...]
  merge_audio_effects.py --new OUTPUT_XML --uuids ee_uuids.h [--streams ...]
"""
import argparse
import re
import sys
import xml.etree.ElementTree as ET

LIB_NAME = "easyeffects"
LIB_PATH = "libeasyeffects_hal.so"
MASTER_NAME = "easyeffects_master"
EFFECT_PREFIX = "easyeffects_"
DEFAULT_STREAMS = ["music", "ring", "alarm", "notification", "voice_call"]


def parse_uuids(path):
    text = open(path, encoding="utf-8").read()
    entry = re.compile(
        r'\{\s*"([a-z0-9_]+)"\s*,\s*"[^"]*"\s*,\s*\{'
        r'\s*(0x[0-9a-fA-F]+)\s*,\s*(0x[0-9a-fA-F]+)\s*,\s*(0x[0-9a-fA-F]+)\s*,\s*(0x[0-9a-fA-F]+)\s*,'
        r'\s*\{([^}]*)\}\s*\}'
    )
    out = []
    for m in entry.finditer(text):
        eid = m.group(1)
        low, mid, hi, seq = (int(m.group(i), 16) for i in (2, 3, 4, 5))
        node = [int(x, 16) for x in re.findall(r"0x[0-9a-fA-F]+", m.group(6))]
        if len(node) != 6:
            raise ValueError(f"bad node bytes for {eid}: {node}")
        seq_hi, seq_lo = (seq >> 8) & 0xFF, seq & 0xFF
        uuid = (
            f"{low:08x}-{mid:04x}-{hi:04x}-{seq_hi:02x}{seq_lo:02x}-"
            + "".join(f"{b:02x}" for b in node)
        )
        out.append((eid, uuid))
    if not out:
        raise ValueError(f"no UUID entries found in {path}")
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("original", nargs="?", help="vendor audio_effects.xml (omit with --new)")
    ap.add_argument("output", help="merged XML to write")
    ap.add_argument("--new", action="store_true", help="create a fresh XML with no vendor content")
    ap.add_argument("--uuids", required=True, help="path to generated ee_uuids.h")
    ap.add_argument("--streams", default=",".join(DEFAULT_STREAMS))
    args = ap.parse_args()

    streams = [s for s in args.streams.split(",") if s]

    if args.new:
        root = ET.Element("audio_effects_conf", {"version": "2.0"})
        ns = ""
    else:
        if not args.original:
            ap.error("original XML is required unless --new is given")
        # Keep comments out of the way; namespaces are preserved on re-emit.
        tree = ET.parse(args.original)
        root = tree.getroot()
        local = root.tag.split("}")[-1]
        if local != "audio_effects_conf":
            raise ValueError(f"unexpected root element in {args.original}: {root.tag}")
        ns = root.tag[1:root.tag.index("}")] if root.tag.startswith("{") else ""
        if ns:
            ET.register_namespace("", ns)

    def q(tag):
        return f"{{{ns}}}{tag}" if ns else tag

    def find_child(parent, tag):
        for c in parent:
            if c.tag == q(tag):
                return c
        return None

    def ensure_child(parent, tag):
        c = find_child(parent, tag)
        if c is None:
            c = ET.SubElement(parent, q(tag))
        return c

    # --- libraries ---
    libs = ensure_child(root, "libraries")
    for c in list(libs):
        if c.tag == q("library") and c.get("name") == LIB_NAME:
            libs.remove(c)
    ET.SubElement(libs, q("library"), {"name": LIB_NAME, "path": LIB_PATH})

    # --- effects ---
    uuids = parse_uuids(args.uuids)
    master_uuid = None
    effect_uuids = []
    for eid, uuid in uuids:
        if eid == "master":
            master_uuid = uuid
        else:
            effect_uuids.append((eid, uuid))
    if master_uuid is None:
        raise ValueError("master UUID missing from ee_uuids.h")

    effects = ensure_child(root, "effects")
    for c in list(effects):
        if c.tag == q("effect") and (c.get("name") or "").startswith(EFFECT_PREFIX):
            effects.remove(c)
    ET.SubElement(effects, q("effect"), {"name": MASTER_NAME, "library": LIB_NAME, "uuid": master_uuid})
    for eid, uuid in effect_uuids:
        ET.SubElement(effects, q("effect"), {"name": EFFECT_PREFIX + eid, "library": LIB_NAME, "uuid": uuid})

    # --- postprocess streams ---
    post = ensure_child(root, "postprocess")
    existing = {}
    for c in list(post):
        if c.tag == q("stream"):
            existing[c.get("type")] = c
    for stype in streams:
        stream = existing.get(stype)
        if stream is None:
            stream = ET.SubElement(post, q("stream"), {"type": stype})
        for c in list(stream):
            if c.tag == q("apply") and (c.get("effect") or "").startswith(EFFECT_PREFIX):
                stream.remove(c)
        ET.SubElement(stream, q("apply"), {"effect": MASTER_NAME})

    if ns:
        ET.register_namespace("", ns)
    ET.indent(root, space="    ")
    xml = ET.tostring(root, encoding="unicode") + "\n"
    with open(args.output, "w", encoding="utf-8") as f:
        f.write(xml)
    print(f"wrote {args.output}: {len(effect_uuids)} effects + master, streams={streams}")


if __name__ == "__main__":
    try:
        main()
    except Exception as exc:  # noqa: BLE001 - CLI error reporting
        print(f"merge_audio_effects.py: {exc}", file=sys.stderr)
        sys.exit(1)
