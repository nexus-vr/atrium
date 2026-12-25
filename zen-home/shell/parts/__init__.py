"""Parts of the desktop service. Every module in this folder loads by itself:
start(shell) runs at login, and WORDS = {word: function} are the words it
answers, like on_WORD in zen-shell ("word:text" calls function("text")). One
that fails is logged and left out."""
import importlib
import pkgutil
import traceback


def load(shell):
    for module in pkgutil.iter_modules(__path__):
        try:
            part = importlib.import_module(f"parts.{module.name}")
            part.start(shell)
            shell.words.update(part.WORDS)
        except Exception:  # noqa: BLE001 - the others still load
            print(f"zen-shell: left out parts/{module.name}.py", flush=True)
            traceback.print_exc()
