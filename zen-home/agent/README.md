# Zen agent API

How an AI drives the Zen desktop: read what's on screen as text, act on it,
manage windows in space, all through one fast local API.

| Front end | Use |
| --- | --- |
| `zen-agent METHOD [args]` | command line, for any agent with a shell |
| `zen-agent-mcp` | MCP server: tools `zen_<method>` (registered in Hermes as `zen`, in Claude Code as `zen`) |
| `zen-agent-http` | HTTP on 127.0.0.1:7710: OpenAI-style function list, OpenAPI spec, one POST per call |
| `$XDG_RUNTIME_DIR/zen-agent.sock` | the socket itself: one JSON line per request |

`zen-agentd` serves all three. It starts at login, keeps the accessibility
connection warm, and starts itself on first use if needed. Each request is
logged to `~/.local/state/zen/zen-agent.log` with its time.

## Why it's fast

Screenshot-and-click agents pay for an image and a model call per step.
Here, in line with research on desktop agents (UFO2's GUI–API hybrid and
multi-action execution, accessibility-tree agents, declarative OS interfaces):

- **Text, not pixels.** Apps are read through the Linux accessibility
  interface. A window is a few hundred tokens, list rows fold into one line,
  and labels that repeat a control are dropped.
- **Stable refs.** Every control gets a ref (`e12`) that stays the same
  across snapshots for as long as the element exists. No re-looking needed to
  act.
- **Every action reports what changed** (`changed / new / gone` lines), so a
  separate look to check is rarely needed.
- **Declarative actions.** `set_text` fills a field in one step (no typing),
  `toggle on=true` does nothing if it's already on, `menu "File > Save As"`
  walks a whole menu, and `set_value` sets a slider.
- **Batches.** `do` runs many steps in one call, each with an optional
  `expect` check, and stops at the first failure.
- **Macros.** A working sequence can be saved and replayed by name with
  arguments: one call instead of a re-plan.
- **Waiting, not sleeping.** `wait text=Saved` returns the moment it holds.
- **Shortcuts and names before pointing.** `key ctrl+s`, `launch files`,
  `open URL`. Pointer clicks (`click_at`, `double_click`) are there for
  canvases and unreadable apps, and `screenshot` is the last resort.
- **Warm daemon.** About 0.1 s for a window list and 0.3 s for a full state,
  with no Python or library start-up per call.

## Methods

Start with `state`. `zen-agent help` lists everything; the docstrings in
`zen_agent_core.py` are the reference.

**See**
- `state`: open windows plus the focused window's controls.
- `overview lines=`: every window with a few lines of what it shows, one call
- `windows`: id, app, title, size and focus of each window.
- `snapshot window= query= offset= everything=`: one window's elements, with refs.
- `find QUERY window=all`: matching elements in one window or in all of them.
- `read ref=`: the full text of an element, or of the whole window.
- Terminals (kitty): `snapshot` gives the screen text, `read` the whole scrollback;
  `type` then `key Return` reports the new output.
- `inspect REF`: role, states, actions, value and box of one element.

**Act on elements** (by ref, or by name in the focused window)
- `click`, `double_click`, `right_click`, `click_at x y window=`
- `set_text REF TEXT submit=true`, `type TEXT`, `key "ctrl+s"` (or a list of keys)
- `toggle REF on=true`, `select REF`, `set_value REF N`, `focus REF`
- `scroll amount=5 ref=|window=`, `scroll_to REF`, `menu "File > Save As"`
- `fill fields={"Email": "a@b.c", "Plan": "Pro", "Send me news": true} press="Create account"`:
  a whole form in one call (text fields, check boxes, drop-downs), in web pages and apps

**Windows in space**
- `window ACTION window=`, where ACTION is one of:
  - `focus`
  - `front`: in front of the user
  - `close`
  - `resize width= height=` (pixels)
  - `zoom factor=` (bigger in space, same pixels)
  - `place angle= up= distance=` (degrees right, meters up, meters away). It moves a
    little nearer or farther if it would cut through another window; `exact=true` skips that.
- `arrange tile|free|row|stack windows=[...]`: `row` puts the given windows side by side
  (left to right, under the top bar) and steps the others back, each a little farther;
  it says what it placed, so there's no need to look again
- `window="this"` (any call taking a window): the window the controller points at, or
  pointed at in the last 15 s; `windows` marks it `[pointed at]`
- `window="left"` / `"right"` / `"ahead"` (also `"far left"`, `"behind"`): picks a window by
  where it is around the user; `windows` marks each one's side
- windows marked `[run by a bot: leave alone]` (a browser started with a remote-debugging
  port or automation switch, such as another program's own Chrome) are skipped by
  `browser`, and refused when picked by name; by id they still work
- `layout action=save|restore|list|delete name= launch=`: named window layouts ("save this as work"); restore matches windows by app and title, launch=true opens missing apps
- `undo`: windows back where they were before the last window/arrange call (repeatable)
- `launch APP args=[...]`: waits for the window and returns it. `app=[...]` (or plain
  launches in a row inside `do`) starts several apps together.
- `open FILE_OR_URL`, `apps QUERY`, `home`

**Web** (Chrome, Chromium, Firefox; about 0.1–1 s a call)
- `browser` with an action:
  - `state`: the url, page title and tabs
  - `go url=`: waits until the new page has its title and content, then returns the start
    of its text (about 1 s)
  - `text max_chars=`: the page as text in reading order (`#` headings, links inside sentences)
  - `links query=`: links with refs and addresses; `click REF` follows one and returns the new page
  - `tab tab=` (a ref, a number or a title), `new url=`, `close`
  - `back`, `forward`, `reload`

**Flow**
- `do STEPS`: a batch, for example
  `[{"launch":"calculator"},{"click":"7"},{"click":"+"},{"click":"8"},{"click":"=","expect":"15"}]`
- `wait text=|window=|gone= timeout=`
- `events since= wait= match=`: windows opened, closed, focused or retitled since event
  `since`; waits for the first (or one containing `match`) instead of polling
- `macro save|run|list|delete name= steps= args=`: save without steps keeps what was just done (controls by name, apps by name, so it replays later); `mark` starts a request

**System**
- `notifications limit=`: recent desktop notifications (they also arrive as `events`)
- `clipboard [text]`, `notify TITLE BODY`, `volume level= mute=`, `media play-pause|next|status`
- `shell COMMAND`
- `note action=add|list|show|append|remove text= title= id=`: note cards pinned in the room
  (each its own window; they come back at login where they were left). `show` brings
  them all in front of the user; `append` adds a line to one, found by id or title words.
- `files action=search|recent|list|info|open|copy|move|mkdir|trash query= path= to= content=`:
  files without the Files app. `list` is newest first, with times. Search matches names at word starts, your own folders
  first; `content=true` searches inside documents (localsearch). Trash asks first.

- `watch text= window= gone= minutes= say=` / `watch action=list|cancel id=`: tell the
  user later (notification + voice) when text shows up in a window (terminals and games
  too, by OCR), goes away, a window opens, or after some minutes. Returns at once.

**Safety**: clicks on Delete / Send / Pay / Don't Save style buttons, Delete in Files,
`files trash` and destructive shell commands answer `CONFIRM FIRST: …` until repeated
with `confirm=true`. Hermes asks you before repeating.
- `ocr window= query=`: text read from a window's pixels, each with its click position (for games, canvases, apps without accessibility); about 0.5 s
- `click_text text= window= nth=`: find text by OCR and click it
- `wait_text text= window= timeout= gone=`: wait until text appears (or disappears) in a window's pixels
- `screenshot window=`: one window's own pixels in about 50 ms (coordinates match `click_at`); without `window`, the headset view (about 2 s). Over MCP the image itself comes back.

## Examples

```sh
zen-agent launch calculator
zen-agent do '[{"click":"7"},{"click":"×"},{"click":"6"},{"click":"=","expect":"42"}]'
zen-agent snapshot window=files query=Downloads
zen-agent window place window=chrome angle=-35 distance=1.4
zen-agent browser go url=example.com
zen-agent browser links query=docs
zen-agent macro save name=search steps='[{"launch":"chrome"},{"key":"ctrl+l"},{"type":"{0}"},{"key":"Return"}]'
zen-agent macro run name=search args='["shadcn ui"]'
```

## Speed check

`zen-agent-bench [runs]` opens Calculator, works out 12 × 9 through the API,
reads windows and files, closes it, and prints each step's time next to the
previous run's (log: `~/.local/state/zen/agent-bench.csv`). On 21 Dec: about
3.8 s in all, 1.8 s of it Calculator starting.

## HTTP

For AI tools without MCP (OpenAI-style function calling, n8n, scripts):

```sh
T=$(cat $XDG_RUNTIME_DIR/zen-agent-http.token)      # new each login, only you can read it
curl -H "Authorization: Bearer $T" 127.0.0.1:7710/tools          # function definitions
curl -H "Authorization: Bearer $T" 127.0.0.1:7710/openapi.json   # OpenAPI 3.1
curl -H "Authorization: Bearer $T" -X POST 127.0.0.1:7710/call/state -d '{}'
curl -H "Authorization: Bearer $T" -X POST 127.0.0.1:7710/call/click -d '{"ref": "e12"}'
```

Each answer is `{"ok": true, "result": "...", "ms": 3}`; `screenshot` adds the
PNG as base64 in `"image"`. A tool-calling loop can pass `/tools` straight to the
model as its `tools` and send each call to `/call/<name>` with the arguments as
the body. Requests from web pages (an `Origin` header, or a `Host` other than
this machine) are refused. A lost answer is not retried, since the action may
already have happened.

## Behind it

- Zen publishes `$XDG_RUNTIME_DIR/zen-windows.json` with each window's id,
  app, title, pid, size, position and focus, and `zen-shell.json` with the
  head pose and tiling state.
- Zen takes commands on the FIFO `$XDG_RUNTIME_DIR/zen-control`:
  - `focus|front|close ID`
  - `resize ID W H`
  - `zoom ID F`
  - `place ID ANGLE UP DIST`
  - `move ID X Y Z`
  - `click ID X Y [BUTTON] [COUNT]`
  - `scroll ID X Y AMOUNT`
  - `tile on|off|toggle`
- Keys go through `zen-type` (Wayland virtual keyboard; `--combo ctrl+s`).
