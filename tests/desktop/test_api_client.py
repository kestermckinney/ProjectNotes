#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""A client of the local API that shares no code with Project Notes.

Usage: test_api_client.py DATA_FOLDER

It finds the running server through api-endpoint.json, the way an MCP server
does, and exits with 0 when every step works.
"""
import json
import os
import socket
import sys


class Client:
    def __init__(self, data_folder):
        with open(os.path.join(data_folder, "api-endpoint.json"), encoding="utf-8") as file:
            endpoint = json.load(file)
        assert endpoint["apiVersion"] == 1, endpoint
        name = endpoint["socket"]
        if name.startswith("\\\\.\\pipe\\"):
            self.stream = open(name, "r+b", buffering=0)
        else:
            connection = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
            connection.settimeout(10)
            connection.connect(name)
            self.stream = connection.makefile("rwb")
        self.next_id = 0

    def call(self, method, **params):
        self.next_id += 1
        request = {"jsonrpc": "2.0", "id": self.next_id, "method": method, "params": params}
        self.stream.write(json.dumps(request).encode() + b"\n")
        self.stream.flush()
        reply = json.loads(self.stream.readline())
        assert reply["jsonrpc"] == "2.0" and reply["id"] == self.next_id, reply
        return reply

    def ok(self, method, **params):
        reply = self.call(method, **params)
        assert "result" in reply, reply
        return reply["result"]


def main():
    client = Client(sys.argv[1])
    assert client.call("app.info")["error"]["data"]["code"] == "hello-required"
    client.ok("api.hello", client="test_api_client.py", apiVersion=1)
    methods = {m["name"]: m for m in client.ok("api.describe")["methods"]}
    assert methods["records.delete"]["effect"] == "delete"

    project = client.ok("projects.list")["projects"][0]
    created = client.ok("items.create", project=project["number"], name="Añadido 日本 \"quoted\"")
    item = client.ok("items.get", project=project["number"], number=created["item"]["number"])["item"]
    assert item["name"] == "Añadido 日本 \"quoted\"", item

    deleted = client.ok("records.delete", entity="item_tracker", id=item["id"], revision=item["revision"])
    assert client.call("items.get", id=item["id"])["error"]["data"]["code"] == "not-found"
    client.ok("records.restore", deletion_id=deleted["deletion_id"])
    assert client.ok("items.get", id=item["id"])["item"]["revision"] == item["revision"]
    print("ok")


if __name__ == "__main__":
    main()
