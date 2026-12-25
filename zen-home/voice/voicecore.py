"""The parts every voice mode shares: the microphone, one detector that
tells speech from the room and the user from Atrium's own voice, and one
speech player that everything Atrium says goes through.

Used by zen-voice (the service) and zen-say (its command-line client)."""

import json
import os
import queue
import re
import socket
import subprocess
import threading
import time
import urllib.error
import urllib.request

import numpy as np

RUNTIME_DIR = os.environ.get("XDG_RUNTIME_DIR", f"/run/user/{os.getuid()}")
LOG = os.path.expanduser("~/.local/state/zen/voice.log")
OPENAI_KEY_FILE = os.path.expanduser("~/.config/zen-desktop/openai-key")
SETTINGS_FILE = os.path.expanduser("~/.config/zen-desktop/live.json")
TTS_DIR = os.path.expanduser("~/.local/share/atrium/tts")  # from atrium-ai-setup
PIPER_VOICE = os.environ.get("ZEN_VOICE", f"{TTS_DIR}/voices/en_GB-alba-medium.onnx")

QUEST_PORT = 50052
MIC_RATE = 16000
OUT_RATE = 24000   # the player's rate: OpenAI's voices are 24 kHz
FRAME = 320        # samples: 20 ms at 16 kHz

# Speech: a frame counts when it's clearly above the quiet room
MIN_LEVEL = 150          # RMS of 20 ms of 16-bit audio, at least
OVER_ROOM = 3.0          # times the quiet room's level
# Interrupting: the headset microphone has no echo cancelling, so while
# Atrium speaks the detector also learns how loud its voice is in the mic,
# and only the user clearly louder than both, for a moment, trips it.
BARGE_MIN = 220
BARGE_OVER_ECHO = 2.0
BARGE_FRAMES = 5         # 100 ms over the line
BARGE_GRACE = 0.4        # seconds after Atrium starts with no trips
PRE_ROLL = 20            # frames (400 ms) kept, so the first words aren't lost
SPEAK_TAIL = 0.35        # seconds after playback still counted as speaking


def log(message):
    try:
        os.makedirs(os.path.dirname(LOG), exist_ok=True)
        with open(LOG, "a") as file:
            file.write(time.strftime("%H:%M:%S ") + message + "\n")
    except OSError:
        pass


def settings():
    try:
        with open(SETTINGS_FILE) as file:
            return json.load(file)
    except (OSError, ValueError):
        return {}


def read_key():
    try:
        with open(OPENAI_KEY_FILE) as file:
            return file.read().strip()
    except OSError:
        return ""


# --- the microphone ----------------------------------------------------------

class QuestMicrophone:
    """The headset microphone, streamed by Zen Mirror over adb."""

    name = "Quest microphone"

    def __init__(self):
        subprocess.run(["adb", "forward", f"tcp:{QUEST_PORT}", f"tcp:{QUEST_PORT}"],
                       check=True, capture_output=True, timeout=5)
        self.sock = socket.create_connection(("127.0.0.1", QUEST_PORT), timeout=3)
        self.sock.settimeout(1.0)
        # adb accepts the connection even when nothing listens on the
        # headset; the first audio proves the app is there.
        first = self.sock.recv(4096)
        if not first:
            raise OSError("Zen Mirror is not streaming (is it running?)")
        self.pending = first

    def read(self):
        if self.pending:
            data, self.pending = self.pending, b""
            return data
        try:
            return self.sock.recv(4096)
        except socket.timeout:
            return None

    def close(self):
        try:
            self.sock.close()
        except OSError:
            pass


class PcMicrophone:
    """The PC's default microphone, through PipeWire."""

    name = "PC microphone"

    def __init__(self):
        self.process = subprocess.Popen(
            ["pw-record", "--rate", str(MIC_RATE), "--channels", "1", "--format", "s16", "-"],
            stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)

    def read(self):
        return os.read(self.process.stdout.fileno(), 4096)

    def close(self):
        self.process.terminate()
        try:
            self.process.wait(timeout=2)
        except subprocess.TimeoutExpired:
            self.process.kill()


def open_microphone():
    try:
        return QuestMicrophone()
    except (OSError, subprocess.SubprocessError) as error:
        log(f"Quest microphone unavailable ({error}); using the PC microphone")
        return PcMicrophone()


# --- hearing: one detector for every mode -------------------------------------

class Detector:
    """Follows the quiet room's level, and while Atrium speaks, its own voice
    in the mic. feed() says whether a frame is speech, and whether the user
    just talked over Atrium."""

    def __init__(self):
        self.room = None
        self.echo = None
        self.loud_run = 0
        self.peak = 0.0
        self.logged = 0.0

    def feed(self, level, speaking, since_start):
        """(is_speech, interrupted) for one 20 ms frame."""
        if self.room is None:
            self.room = min(level, 200.0)
        if not speaking:
            self.echo = None
            self.loud_run = 0
            is_speech = level > max(MIN_LEVEL, self.room * OVER_ROOM)
            if not is_speech:
                self.room = 0.95 * self.room + 0.05 * level
            return is_speech, False
        if self.echo is None:
            self.echo = self.room
        line = max(BARGE_MIN, self.room * OVER_ROOM, self.echo * BARGE_OVER_ECHO)
        self.peak = max(self.peak, level)
        if level > line and since_start >= BARGE_GRACE:
            self.loud_run += 1
        else:
            self.loud_run = 0
            self.echo = 0.92 * self.echo + 0.08 * level
        if self.loud_run >= BARGE_FRAMES:
            log(f"interrupted: level {level:.0f} over {line:.0f} "
                f"(room {self.room:.0f}, Atrium's voice {self.echo:.0f})")
            self.loud_run = 0
            self.echo = None
            return True, True
        if time.monotonic() - self.logged > 5:
            self.logged = time.monotonic()
            log(f"while speaking: room {self.room:.0f}, Atrium's voice {self.echo:.0f}, "
                f"loudest {self.peak:.0f}")
            self.peak = 0.0
        return False, False

    def meter(self, loudest):
        """0..1 above the room, for the orb."""
        return round(max(0.0, min(1.0, (loudest - (self.room or 0) * 1.5) / 1500)), 3)


# --- speaking: one player for everything Atrium says --------------------------

class Speaker:
    """One audio stream (24 kHz, into the default sink: the headset). play()
    never blocks; stop() cuts off at once."""

    def __init__(self):
        self.process = None
        self.queue = queue.Queue()
        self.generation = 0
        self.until = 0.0      # when what's been queued finishes playing
        self.started = 0.0    # when the current stretch of speech began
        self.item_id = None   # a call's reply item being played, for truncating
        self.item_start = 0.0
        self.item_ms = 0.0
        self.lock = threading.Lock()
        threading.Thread(target=self._writer, daemon=True).start()

    def _open(self):
        self.process = subprocess.Popen(
            ["pacat", "--raw", "--format=s16le", f"--rate={OUT_RATE}", "--channels=1",
             "--latency-msec=80", "--client-name=Atrium voice", "--stream-name=Atrium"],
            stdin=subprocess.PIPE, stderr=subprocess.DEVNULL)

    def _writer(self):
        while True:
            generation, pcm = self.queue.get()
            if generation != self.generation:
                continue  # cut off before it played
            process = self.process
            if process is None or process.poll() is not None:
                self._open()
                process = self.process
            try:
                process.stdin.write(pcm)
                process.stdin.flush()
            except (BrokenPipeError, OSError, ValueError):
                pass

    def play(self, pcm, item_id=None):
        if not pcm:
            return
        seconds = len(pcm) / 2 / OUT_RATE
        with self.lock:
            now = time.monotonic()
            if now >= self.until:
                self.started = now + 0.08
            if item_id != self.item_id:
                self.item_id, self.item_start, self.item_ms = item_id, max(now, self.until), 0.0
            self.item_ms += seconds * 1000
            self.until = max(self.until, now + 0.08) + seconds
            self.queue.put((self.generation, pcm))

    def speaking(self):
        return time.monotonic() < self.until + SPEAK_TAIL

    def since_start(self):
        return time.monotonic() - self.started

    def played_ms(self):
        """How much of the current call reply has been heard."""
        return int(max(0.0, min(self.item_ms, (time.monotonic() - self.item_start) * 1000)))

    def stop(self):
        with self.lock:
            self.generation += 1
            self.until = 0.0
            self.item_id = None
            process, self.process = self.process, None
        if process is not None:
            try:
                process.kill()  # also frees the writer if it's blocked on it
            except OSError:
                pass


def resample(samples, rate_in, rate_out):
    """int16 samples from one rate to another (linear)."""
    if not len(samples) or rate_in == rate_out:
        return samples
    n_out = max(1, int(len(samples) * rate_out / rate_in))
    x_new = np.linspace(0, len(samples) - 1, n_out)
    return np.interp(x_new, np.arange(len(samples)), samples.astype(np.float32)).astype(np.int16)


# --- Atrium's voice for replies: OpenAI, else the offline Piper voice ---------

def split_for_speech(text):
    """The first sentence alone (so speaking starts sooner), then the rest."""
    text = re.sub(r"\s+", " ", text).strip()
    match = re.search(r"(?<=[.!?…])\s+", text)
    if match and 20 <= match.start() < len(text) - 10:
        return [text[:match.start()], text[match.end():]]
    return [text]


def openai_stream(key, text, voice, model, chunks):
    """Streams 24 kHz PCM for text into the chunks queue; None ends it, an
    exception instead means it failed."""
    body = json.dumps({"model": model, "input": text, "voice": voice, "response_format": "pcm",
                       "instructions": "Speak warmly and naturally, at an unhurried pace."}).encode()
    request = urllib.request.Request("https://api.openai.com/v1/audio/speech", data=body, headers={
        "Authorization": f"Bearer {key}", "Content-Type": "application/json",
        "User-Agent": "zen-voice/1.0"})
    try:
        with urllib.request.urlopen(request, timeout=20) as response:
            carry = b""
            while True:
                data = response.read(4800)
                if not data:
                    break
                data = carry + data
                even = len(data) - len(data) % 2
                carry = data[even:]
                chunks.put(data[:even])
        chunks.put(None)
    except urllib.error.HTTPError as error:
        chunks.put(RuntimeError(f"OpenAI voice {error.code}: "
                                f"{error.read()[:300].decode(errors='replace')}"))
    except Exception as error:  # noqa: BLE001 - offline, timeout...
        chunks.put(error)


def piper_stream(text, play, cancelled):
    """Says text with the offline Piper voice, through play()."""
    rate = 22050
    try:
        with open(PIPER_VOICE + ".json") as file:
            rate = int(json.load(file).get("audio", {}).get("sample_rate", rate))
    except (OSError, ValueError):
        pass
    tts = subprocess.Popen([f"{TTS_DIR}/.venv/bin/piper", "-m", PIPER_VOICE, "--output-raw"],
                           stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                           stderr=subprocess.DEVNULL)
    tts.stdin.write((text + "\n").encode())
    tts.stdin.close()
    carry = b""
    while not cancelled():
        data = tts.stdout.read(8192)
        if not data:
            break
        data = carry + data
        even = len(data) - len(data) % 2
        carry = data[even:]
        play(resample(np.frombuffer(data[:even], dtype=np.int16), rate, OUT_RATE).tobytes())
    tts.kill()


def say(text, speaker, cancelled, voice=None):
    """Says text through speaker in OpenAI's voice (Piper if that fails);
    returns once it's all queued. cancelled() stops it early. voice: the
    speaking agent's (agents.voice_of), else live.json's."""
    config = settings()
    key = read_key()
    pieces = split_for_speech(text)
    if not key:
        piper_stream(text, speaker.play, cancelled)
        return "piper"
    voice = voice or config.get("voice", "marin")
    model = config.get("tts_model", "gpt-4o-mini-tts")
    streams = []
    for piece in pieces:  # fetched side by side: no gap between them
        chunks = queue.Queue()
        threading.Thread(target=openai_stream, args=(key, piece, voice, model, chunks),
                         daemon=True).start()
        streams.append(chunks)
    for index, chunks in enumerate(streams):
        while True:
            if cancelled():
                return "cancelled"
            item = chunks.get()
            if item is None:
                break
            if isinstance(item, Exception):
                log(f"OpenAI voice failed, using Piper: {item}")
                piper_stream(" ".join(pieces[index:]), speaker.play, cancelled)
                return "piper"
            speaker.play(item)
    return "openai"
