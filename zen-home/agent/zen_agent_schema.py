"""Tool schemas for the Zen agent API, shared by its MCP and HTTP front ends.

Every zen-agentd method is described by its Python signature; this adds the
JSON types of its arguments.
"""

import json
import os

# what `zen-agentd --describe` prints: the tools can be listed without a desktop
SAVED = os.path.join(os.path.dirname(os.path.realpath(__file__)), "tools.json")

TYPES = {
    "ref": "string", "text": "string", "window": "string", "query": "string",
    "keys": "string", "app": "string", "path": "string", "target": "string",
    "action": "string", "layout": "string", "name": "string", "title": "string",
    "body": "string", "command": "string", "gone": "string",
    "url": "string", "tab": "string", "press": "string", "fields": "object", "match": "string", "since": "integer",
    "steps": "array", "args": "array", "windows": "array",
    "submit": "boolean", "observe": "boolean", "everything": "boolean",
    "on": "boolean", "mute": "boolean", "stop_on_error": "boolean", "content": "boolean",
    "to": "string", "say": "string", "id": "string", "minutes": "number",
    "max_lines": "integer", "offset": "integer", "limit": "integer",
    "max_chars": "integer", "width": "integer", "height": "integer",
    "timeout": "number", "wait": "number", "angle": "number", "up": "number",
    "distance": "number", "factor": "number", "value": "number",
    "level": "number",
}
HIDDEN = {"help"}

# actions that stop with "CONFIRM FIRST" when they can't be undone
CONFIRMABLE = {"click", "double_click", "click_text", "key", "shell", "do", "files"}


def described(client):
    """The methods, from the running service. Without one, as they were saved: an
    AI program that starts before the desktop would else never see the tools."""
    from zen_agent_client import SESSION_ENV
    if os.path.exists(SESSION_ENV):
        try:
            return client.call("_describe")["result"]
        except (OSError, KeyError):
            pass
    with open(SAVED) as file:
        return json.load(file)


def tool_list(client):
    tools = []
    for m in described(client):
        if m["name"] in HIDDEN:
            continue
        props, required = {}, []
        for p in m["params"]:
            schema = {}
            kind = TYPES.get(p["name"])
            if kind == "array":
                schema = {"type": "array", "items": {}}
            elif kind:
                schema = {"type": kind}
            if p["default"] is not None:
                schema["default"] = p["default"]
            props[p["name"]] = schema
            if p["required"]:
                required.append(p["name"])
        if m["name"] in CONFIRMABLE:
            props["confirm"] = {"type": "boolean", "description":
                                "true only after the user agreed to an action that was "
                                "stopped with CONFIRM FIRST"}
        schema = {"type": "object", "properties": props}
        if required:
            schema["required"] = required
        tools.append({"name": m["name"], "description": m["doc"],
                      "inputSchema": schema})
    return tools
