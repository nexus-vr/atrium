"""A live voice call with Atrium (OpenAI Realtime), run by zen-voice.

The service hands it the microphone's audio (already held back while
Atrium speaks, see voicecore.Detector) and plays what it says through the
shared speaker. Anything real it hands to Atrium, the desktop agent, by
calling its "atrium" tool: the panel runs that like a typed request and
sends the answer back, and the voice says it.

Events (to the panel): live-state, live-heard, live-said, live-delegate,
live-stop, live-error."""

import asyncio
import base64
import json
import threading

import websockets

from voicecore import MIC_RATE, OUT_RATE, log, read_key, resample, settings

PERSONA = (
    "You are Atrium, the voice of the user's spatial desktop: a Linux workspace they use in a "
    "Quest headset. Talk like a friendly, capable colleague sitting next to them: warm, natural "
    "and conversational, never robotic or performative.\n"
    "- Talk the way a person would and vary your wording. Never answer with a stock phrase on "
    "its own, like 'On it.' or 'Done.'\n"
    "- When they ask you to do something, first say in one natural sentence what you're about "
    "to do and how ('Sure, I'll open Chrome and pull up the Premier League table.').\n"
    "- When it's done, tell them what you did and how it went in a sentence or two, with "
    "anything worth knowing: what you found, where you put it, what you chose and why. Don't "
    "read out what is plainly on their screen.\n"
    "- If something takes a while, give a short update on what you're doing now.\n"
    "- Answer questions directly first, then add the useful detail. Thanks or small talk gets "
    "a short, friendly reply.\n"
    "- Don't keep offering more help or saying you're here or ready, and don't fill silences. "
    "If you hear only noise, silence, or the user talking to someone else, say nothing.\n"
    "- Say 'I', not 'the agent', 'the tool' or 'Hermes'. Mention Claude only if they ask.\n"
    "- If something fails, say what went wrong in plain words and what you'll try next or "
    "need from them. No long apologies.\n"
    "- Stop when the user interrupts; don't repeat yourself.\n\n"
    "Delegation policy: you have one backend tool, atrium, the agent that runs this computer: it "
    "sees and drives the desktop (windows, apps, browser, clicks, typing), works with files, runs "
    "commands and code, installs things, changes settings, sets reminders and schedules, and "
    "looks things up. "
    "Call it whenever the user asks you to do, open, close, find, check, read, write, arrange, "
    "remember or look up anything, or asks about what is on screen. Pass their request in their "
    "own words, with any detail from earlier in the call that it needs. Before calling, say in one "
    "natural sentence what you're going to do. Never guess or claim a result before the tool "
    "answers; then tell them what it did and found, conversationally, in a sentence or two. Do not call it for greetings, small talk, "
    "or repeating something already said. If the user says stop or changes their mind while it "
    "is working, call stop_atrium, then (if they asked for something else) atrium with the new "
    "request. If you are cut off mid-sentence, don't repeat yourself: answer what they just said."
)

TOOLS = [
    {"type": "function", "name": "atrium",
     "description": "Ask the desktop agent to do something on the Zen desktop or find something "
                    "out. It acts and returns a spoken-style report of what it did and found.",
     "parameters": {"type": "object",
                    "properties": {"request": {"type": "string",
                                               "description": "What the user wants, in their words."}},
                    "required": ["request"]}},
    {"type": "function", "name": "stop_atrium",
     "description": "Stop what the desktop agent is doing right now: use it when the user says "
                    "stop, cancel, never mind, or changes what they want while it is working.",
     "parameters": {"type": "object", "properties": {}}},
]

def persona_for(agent):
    """Another agent's call (Atrium's is PERSONA, unchanged): the same way of
    talking, its own name and job, and one tool that is the agent itself."""
    style = PERSONA.split("Delegation policy:")[0]
    first, _, rest = style.partition("Talk like")
    role = (agent.get("role") or "").strip().rstrip(".")
    who = (f"You are {agent['name']}, one of the AI agents on the user's spatial desktop "
           f"(Atrium is the main one)" + (f". Your job: {role}" if role else "") + ". ")
    abilities = ("it sees and drives the desktop (windows, apps, browser), works with files, "
                 "runs commands and looks things up" if agent.get("desktop") else
                 "your own skills, memory and tools; it can't control the desktop")
    return (who + "Talk like" + rest +
            f"Delegation policy: you have one backend tool, act: it is you doing the real "
            f"work, with your full abilities ({abilities}). Call it whenever the user asks you "
            "to do, find, check, read, write, plan, remember or look up anything beyond small "
            "talk. Pass their request in their own words, with any detail from earlier in the "
            "call that it needs. Before calling, say in one natural sentence what you're going "
            "to do. Never guess or claim a result before it answers; then tell them what you "
            "did and found, conversationally, in a sentence or two. If the user says stop or changes their mind while it is working, "
            "call stop_act, then (if they asked for something else) act with the new request. "
            "If you are cut off mid-sentence, don't repeat yourself: answer what they just said.")


def tools_for(agent):
    if agent is None or agent.get("main"):
        return TOOLS
    return [{"type": "function", "name": "act",
             "description": f"{agent['name']} does what the user asked (with its full abilities) "
                            "and returns a spoken-style report of what it did and found.",
             "parameters": TOOLS[0]["parameters"]},
            {"type": "function", "name": "stop_act",
             "description": "Stop the work in progress right now: use it when the user says "
                            "stop, cancel, never mind, or changes what they want.",
             "parameters": {"type": "object", "properties": {}}}]


QUIET_ERRORS = ("no active response", "cancel", "truncat", "already has an active response")


class LiveCall:
    def __init__(self, speaker, emit, context="", on_end=None, agent=None):
        self.agent = agent  # zen-home/agents info; None or Atrium: PERSONA
        self.speaker = speaker
        self.emit = emit
        self.context = context.strip()
        self.on_end = on_end
        self.loop = None
        self.outbox = None
        self.stopping = None
        self.response = None
        self.cancelled = set()
        self.after_tool = False
        self.ended = threading.Event()
        threading.Thread(target=lambda: asyncio.run(self._run()), daemon=True).start()

    # --- from the service and the panel (any thread) ---------------------------

    def _post(self, message):
        if self.loop is not None and not self.ended.is_set():
            self.loop.call_soon_threadsafe(self.outbox.put_nowait, message)

    def feed(self, samples):
        """16 kHz int16 microphone samples (silence while Atrium speaks)."""
        if len(samples):
            pcm = resample(samples, MIC_RATE, OUT_RATE).tobytes()
            self._post({"type": "input_audio_buffer.append", "audio": base64.b64encode(pcm).decode()})

    def interrupted(self):
        """The user talked over Atrium: stop the reply everywhere."""
        if self.loop is not None:
            self.loop.call_soon_threadsafe(self._barge_in)

    def answer(self, call_id, output):
        self._post({"type": "conversation.item.create",
                    "item": {"type": "function_call_output", "call_id": call_id,
                             "output": str(output)[:4000]}})
        self._post({"type": "response.create"})
        self.after_tool = True

    def text(self, text):
        self._post({"type": "conversation.item.create",
                    "item": {"type": "message", "role": "user",
                             "content": [{"type": "input_text", "text": str(text)}]}})
        self._post({"type": "response.create"})

    def end(self):
        if self.loop is not None and self.stopping is not None:
            self.loop.call_soon_threadsafe(self.stopping.set)

    # --- the call ------------------------------------------------------------

    def _barge_in(self):
        item, heard = self.speaker.item_id, self.speaker.played_ms()
        self.speaker.stop()
        if self.response:
            self.cancelled.add(self.response)
            self.outbox.put_nowait({"type": "response.cancel"})
        if item:
            self.outbox.put_nowait({"type": "conversation.item.truncate", "item_id": item,
                                    "content_index": 0, "audio_end_ms": heard})
        self.emit(event="live-state", state="hearing")

    async def _run(self):
        self.loop = asyncio.get_running_loop()
        self.outbox = asyncio.Queue()
        self.stopping = asyncio.Event()
        try:
            await self._call()
        except Exception as error:  # noqa: BLE001
            log(f"call failed: {error!r}")
            self.emit(event="live-error", text=f"Call dropped: {error}")
        finally:
            self.ended.set()
            self.speaker.stop()
            self.emit(event="live-state", state="ended")
            log("call ended")
            if self.on_end:
                self.on_end(self)

    async def _call(self):
        key = read_key()
        if not key:
            self.emit(event="live-error", text="No OpenAI key in ~/.config/zen-desktop/openai-key")
            return
        config = settings()
        model = config.get("model", "gpt-realtime-2.1")
        voice = config.get("voice", "marin")
        if self.agent is not None:
            voice = self.agent.get("voice") or voice  # the agent's saved voice
        instructions = PERSONA
        if self.agent is not None and not self.agent.get("main"):
            instructions = persona_for(self.agent) + (
                f"\n\nIf asked who or what you are: {self.agent['name']}, one of the agents on "
                f"the user's Atrium desktop, and say your job in a few words. Your voice is "
                f"OpenAI's {model} realtime model, voice '{voice}'. The style notes above are "
                "how you talk, not something to describe yourself with.")
        if self.context:
            instructions += ("\n\nThis call continues a conversation the user has been having "
                             "with you (typed, spoken, and earlier calls). Most recent last; carry "
                             "on from it naturally, and use it to understand what 'it', 'that' or "
                             "'again' mean:\n" + self.context)
        self.emit(event="live-state", state="connecting")
        log(f"call: {model}, voice {voice}, {len(self.context)} characters of conversation")
        ws = await websockets.connect(f"wss://api.openai.com/v1/realtime?model={model}",
                                      additional_headers={"Authorization": f"Bearer {key}"},
                                      max_size=None, ping_interval=20)
        try:
            await ws.send(json.dumps({"type": "session.update", "session": {
                "type": "realtime",
                "instructions": instructions,
                "audio": {
                    "input": {
                        "format": {"type": "audio/pcm", "rate": OUT_RATE},
                        "transcription": {"model": "gpt-4o-mini-transcribe"},
                        "turn_detection": {"type": "semantic_vad", "eagerness": "medium",
                                           "create_response": True, "interrupt_response": True},
                    },
                    "output": {"format": {"type": "audio/pcm", "rate": OUT_RATE}, "voice": voice},
                },
                "tools": tools_for(self.agent),
                "tool_choice": "auto",
            }}))

            async def sender():
                while True:
                    await ws.send(json.dumps(await self.outbox.get()))

            tasks = [asyncio.create_task(sender()), asyncio.create_task(self._receive(ws)),
                     asyncio.create_task(self.stopping.wait())]
            done, pending = await asyncio.wait(tasks, return_when=asyncio.FIRST_COMPLETED)
            for task in pending:
                task.cancel()
            for task in done:
                if not task.cancelled() and task.exception() is not None:
                    raise task.exception()
        finally:
            try:
                await asyncio.wait_for(ws.close(), 2)
            except Exception:  # noqa: BLE001
                pass

    async def _receive(self, ws):
        emit = self.emit
        async for raw in ws:
            event = json.loads(raw)
            kind = event.get("type", "")
            if kind in ("response.output_audio.delta", "response.audio.delta"):
                if event.get("response_id") in self.cancelled:
                    continue  # cut off: the rest of it is still arriving
                self.speaker.play(base64.b64decode(event["delta"]), event.get("item_id"))
                emit(event="live-state", state="speaking")
            elif kind == "response.created":
                self.response = (event.get("response") or {}).get("id")
            elif kind == "input_audio_buffer.speech_started":
                if self.speaker.speaking():
                    self._barge_in()  # the server heard the user over Atrium
                emit(event="live-state", state="hearing")
            elif kind == "input_audio_buffer.speech_stopped":
                emit(event="live-state", state="thinking")
            elif kind == "conversation.item.input_audio_transcription.completed":
                text = (event.get("transcript") or "").strip()
                if text:
                    emit(event="live-heard", text=text)
            elif kind in ("response.output_audio_transcript.done", "response.audio_transcript.done"):
                text = (event.get("transcript") or "").strip()
                if text:
                    emit(event="live-said", text=text, after_tool=self.after_tool)
            elif kind == "response.output_item.done":
                item = event.get("item") or {}
                if item.get("type") != "function_call":
                    continue
                if item.get("name") in ("stop_atrium", "stop_act"):
                    emit(event="live-stop")
                    self.outbox.put_nowait({"type": "conversation.item.create",
                                            "item": {"type": "function_call_output",
                                                     "call_id": item.get("call_id"),
                                                     "output": "Stopped."}})
                    self.outbox.put_nowait({"type": "response.create"})
                elif item.get("name") in ("atrium", "act"):
                    try:
                        request = json.loads(item.get("arguments") or "{}").get("request", "")
                    except ValueError:
                        request = item.get("arguments", "")
                    emit(event="live-delegate", call_id=item.get("call_id"), request=request)
                    emit(event="live-state", state="working")
            elif kind == "response.done":
                status = (event.get("response") or {}).get("status")
                if status == "failed":
                    detail = json.dumps((event.get("response") or {}).get("status_details"))[:300]
                    log(f"response failed: {detail}")
                    emit(event="live-error", text="The voice model failed to answer")
                self.after_tool = False
                self.response = None
                if not self.speaker.speaking():
                    emit(event="live-state", state="listening")
            elif kind == "session.updated":
                emit(event="live-state", state="listening")
                log("session ready")
            elif kind == "error":
                message = (event.get("error") or {}).get("message", "unknown error")
                log(f"error: {message}")
                if not any(k in message.lower() for k in QUIET_ERRORS):
                    emit(event="live-error", text=message)
