#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Writes docs/InterfaceOverview/LocalApiReference.md from the API catalog.

The catalog, projectnotes-api-v1.json, comes from the code: run tst_api with
PN_API_WRITE_CATALOG=1 after changing a method, then this script. With --check
it only reports whether the page is up to date.
"""
import json
import pathlib
import sys

HERE = pathlib.Path(__file__).resolve().parent
CATALOG = HERE / "projectnotes-api-v1.json"
PAGE = HERE.parent / "InterfaceOverview" / "LocalApiReference.md"
EFFECTS = {"read": "Reads", "add": "Adds a record", "change": "Changes a record",
           "delete": "Deletes records", "restore": "Restores records"}


def type_of(schema):
    kinds = schema.get("type", "any")
    kinds = [kinds] if isinstance(kinds, str) else kinds
    names = []
    for kind in kinds:
        if kind == "array":
            names.append("list of " + type_of(schema.get("items", {})))
        elif kind == "string" and schema.get("format"):
            names.append(schema["format"])
        else:
            names.append(kind)
    return " or ".join(names)


def rows(schema, prefix=""):
    required = schema.get("required", [])
    for name, child in schema.get("properties", {}).items():
        about = child.get("description", "")
        choices = child.get("enum") or child.get("items", {}).get("enum")
        if choices:
            about = (about + ". " if about else "") + "One of: " + ", ".join(f"`{c}`" for c in choices if c is not None)
        yield f"| `{prefix}{name}` | {type_of(child)} | {'yes' if name in required else ''} | {about} |"
        if child.get("type") == "object" and child.get("properties"):
            yield from rows(child, f"{prefix}{name}.")


def render(catalog):
    out = ["# Local API Reference", "",
           f"Every method of API version {catalog['apiVersion']}. [Local API](<LocalApi.md>) explains how to turn the API on "
           "and connect to it. The full JSON Schemas, including results, are what `api.describe` returns.", ""]
    for method in catalog["methods"]:
        out += [f"## {method['name']}", "", method["description"], "", f"**Effect:** {EFFECTS[method['effect']]}", ""]
        arguments = list(rows(method["params"]))
        if arguments:
            out += ["| Argument | Type | Required | Description |", "| --- | --- | --- | --- |", *arguments, ""]
        fields = ", ".join(f"`{name}`" for name in method["result"].get("properties", {}))
        out += [f"**Returns:** {fields}", ""]
    return "\n".join(out)


def main():
    page = render(json.loads(CATALOG.read_text(encoding="utf-8")))
    if "--check" in sys.argv:
        if not PAGE.exists() or PAGE.read_text(encoding="utf-8") != page:
            sys.exit(f"{PAGE.name} is out of date. Run docs/api/generate_reference.py.")
    else:
        PAGE.write_text(page, encoding="utf-8", newline="\n")


if __name__ == "__main__":
    main()
