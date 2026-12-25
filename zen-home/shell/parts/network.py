"""Networks: asks for the passwords NetworkManager lacks (Wi-Fi, VPN, mobile), and says when a
network has a page to sign in on or a connection fails.

What is typed goes to NetworkManager. It is kept in the keyring if the connection wants it there,
as GNOME does; NetworkManager itself keeps the others."""
import configparser

import gi

from ask import Ask, Field
from bus import SYSTEM, Object, call, changes, hear, properties, watch
from common import Gio, GLib, notify, open_app

gi.require_version("NM", "1.0")
gi.require_version("Secret", "1")
from gi.repository import NM as Lib  # noqa: E402
from gi.repository import Secret  # noqa: E402

NM, NMP = "org.freedesktop.NetworkManager", "/org/freedesktop/NetworkManager"
MAY_ASK, ASK_AGAIN = 1, 2  # flags of a question
KEYRING, NEVER = 1, 2  # who keeps a password (the setting's "...-flags"): we do, nobody
WIFI, SECURITY, ENTERPRISE = "802-11-wireless", "802-11-wireless-security", "802-1x"
PLACE = Secret.Schema.new("org.freedesktop.NetworkManager.Connection",
                          Secret.SchemaFlags.DONT_MATCH_NAME,
                          dict.fromkeys(("connection-uuid", "setting-name", "setting-key"),
                                        Secret.SchemaAttributeType.STRING))
shell = None
agent = None


def wpa(text):
    """What keeps this from being a WPA password. (64 characters are the key itself.)"""
    if len(text.encode()) < 8:
        return "It has at least 8 characters."
    return "" if len(text.encode()) < 64 or len(text) == 64 else "It has at most 63 characters."


def wanted(connection, setting, hints):
    """The fields to ask for: NetworkManager names its settings, not the questions."""
    there = connection.get(setting, {})
    kind = connection["connection"]["type"]
    if setting == SECURITY:
        how = there.get("key-mgmt", "")
        if how == "none":
            return [Field(f"wep-key{there.get('wep-tx-keyidx', 0)}", "Key")]
        if how == "ieee8021x":
            return [Field("leap-password", "Password")]
        return [Field("psk", "Password", check=wpa)]
    if setting == ENTERPRISE:
        tls = "tls" in there.get("eap", ())[:1]
        fields = {"identity": Field("identity", "Identity" if tls else "Username",
                                    there.get("identity", ""), False),
                  "password": Field("password", "Password"),
                  "private-key-password": Field("private-key-password", "Password of the key")}
        asked = [f for key, f in fields.items() if key in hints]
        return asked or [fields["identity"], fields["private-key-password" if tls else "password"]]
    if setting == "pppoe":
        return [Field("username", "Username", there.get("username", ""), False),
                Field("password", "Password")]
    if kind == "gsm" and "pin" in hints:
        return [Field("pin", "PIN")]
    return [Field("password", "Password")]


def words(connection):
    """What the box says: its title and what the password is for."""
    name = connection["connection"]["id"]
    kind = connection["connection"]["type"]
    if kind == WIFI:
        name = bytes(connection.get(WIFI, {}).get("ssid", ())).decode(errors="replace") or name
        return "Wi-Fi password", f"“{name}” is protected. Its password, please."
    title = {"vpn": "VPN password", "pppoe": "DSL password", "gsm": "Mobile network",
             "802-3-ethernet": "Wired network"}.get(kind, "Network password")
    return title, f"“{name}” asks who you are."


class Question:
    """One question of NetworkManager's: from the keyring, or from a box."""

    def __init__(self, connection, path, setting, hints, flags, invocation):
        self.connection, self.path, self.setting = connection, path, setting
        self.hints, self.flags, self.invocation = hints, flags, invocation
        self.uuid = connection["connection"]["uuid"]
        self.box = self.helper = None
        self.given = {}  # the answers so far
        if setting == "vpn":
            self.ask_helper()
            return
        self.fields = wanted(connection, setting, hints)
        if flags & ASK_AGAIN:
            self.open()
        else:
            self.look_up([f.key for f in self.fields if f.hidden], self.looked)

    # --- the keyring ---------------------------------------------------------------

    def keeper(self, key):
        """Who keeps this password."""
        there = self.connection.get(self.setting, {})
        if self.setting == "vpn":
            return int(there.get("data", {}).get(key + "-flags", 0) or 0)
        return there.get(("wep-key" if key.startswith("wep-key") else key) + "-flags", 0)

    def look_up(self, keys, done):
        """done({key: password}) with those of ours that are in the keyring."""
        flags = Secret.SearchFlags.ALL | Secret.SearchFlags.LOAD_SECRETS
        if self.flags & MAY_ASK:
            flags |= Secret.SearchFlags.UNLOCK  # (which may ask for the keyring's own password)

        def found(_source, result):
            there = {}
            try:
                for item in Secret.password_search_finish(result):
                    key, secret = item.get_attributes().get("setting-key"), item.get_secret()
                    if key in keys and secret:
                        there[key] = secret.get_text()
            except GLib.Error:
                pass  # no keyring
            done(there)
        if any(self.keeper(key) == KEYRING for key in keys):
            Secret.password_search(PLACE, {"connection-uuid": self.uuid,
                                           "setting-name": self.setting}, flags, None, found)
        else:
            done({})

    def looked(self, there):
        if self.invocation is None:
            return  # taken back meanwhile
        self.given = there
        if there and all(f.key in there for f in self.fields if f.hidden):
            self.answer()
        else:
            self.open()

    # --- a VPN's helper --------------------------------------------------------------

    def ask_helper(self):
        """Every kind of VPN has a program that knows what to ask, and looks in the keyring."""
        service = self.connection.get("vpn", {}).get("service-type", "")
        try:
            plugin = Lib.VpnPluginInfo.new_search_file(None, service)
            program = plugin.get_auth_dialog()
        except TypeError:  # there is none
            program = None
        if not program:
            self.refuse("NoSecrets", "Nothing here knows this kind of VPN")
            return
        ours = plugin.lookup_property("GNOME", "supports-external-ui-mode") == "true"
        command = [program, "-u", self.uuid, "-n", self.connection["connection"]["id"],
                   "-s", service, *(["--external-ui-mode"] if ours else []),
                   *(["-i"] if self.flags & MAY_ASK else []),
                   *(["-r"] if self.flags & ASK_AGAIN else [])]
        if plugin.supports_hints():
            command += [word for hint in self.hints for word in ("-t", hint)]
        vpn = self.connection["vpn"]
        text = "".join(f"{kind}_KEY={key}\n{kind}_VAL={value}\n\n" for kind, there in
                       (("DATA", vpn.get("data", {})), ("SECRET", vpn.get("secrets", {})))
                       for key, value in there.items()) + "DONE\n\nQUIT\n\n"

        def finished(helper, result):
            if self.invocation is None:
                return
            try:
                _ok, answer, _ = helper.communicate_utf8_finish(result)
            except GLib.Error:
                answer = None
            self.helped(answer if helper.get_successful() else None)
        try:
            self.helper = Gio.Subprocess.new(
                command, Gio.SubprocessFlags.STDIN_PIPE | Gio.SubprocessFlags.STDOUT_PIPE)
        except GLib.Error as error:
            self.refuse("Failed", error.message)
            return
        self.helper.communicate_utf8_async(text, None, finished)

    def helped(self, text):
        self.helper = None
        if text is None:
            self.refuse("UserCanceled", "The question was cancelled")
        elif text.startswith("[VPN Plugin UI]"):
            there = configparser.ConfigParser(interpolation=None)
            there.read_string(text)
            self.fields = []
            for key in there.sections()[1:]:
                it = there[key]
                if it.getboolean("ShouldAsk", True):
                    self.fields.append(Field(key, it.get("Label", key).rstrip(":"),
                                             it.get("Value", ""), it.getboolean("IsSecret", True)))
                elif it.get("Value"):
                    self.given[key] = it["Value"]
            if self.fields:
                self.open()
            else:
                self.answer()
        else:  # it had a window of its own; the answers are pairs of lines
            lines = text.split("\n")
            self.given = {k: v for k, v in zip(lines[::2], lines[1::2]) if k}
            self.answer()

    # --- the box -----------------------------------------------------------------------

    def open(self):
        if not self.flags & MAY_ASK:
            self.refuse("NoSecrets", "No password is known, and nobody may be asked")
            return
        title, text = words(self.connection)
        self.box = Ask(shell, title, text, self.fields, "Connect", self.typed,
                       lambda: self.refuse("UserCanceled", "The question was cancelled"),
                       "That password didn't work. Try again." if self.flags & ASK_AGAIN else "")
        self.box.present()

    def typed(self, answers):
        self.box.finish()
        self.given.update(answers)
        for key in answers:
            if self.keeper(key) == KEYRING:
                keep(self.connection, self.setting, key, answers[key])
        self.answer()

    # --- the end -------------------------------------------------------------------------

    def end(self):
        """The invocation, if it still waits; the question is over."""
        invocation, self.invocation = self.invocation, None
        agent.questions.pop((self.path, self.setting), None)
        return invocation

    def answer(self):
        there = {"secrets": GLib.Variant("a{ss}", self.given)} if self.setting == "vpn" \
            else {key: GLib.Variant("s", value) for key, value in self.given.items()}
        self.end().return_value(GLib.Variant("(a{sa{sv}})", ({self.setting: there},)))

    def refuse(self, name, text):
        invocation = self.end()
        if name == "UserCanceled":
            agent.cancelled.add(self.path)
        if invocation:
            invocation.return_dbus_error(f"{NM}.SecretAgent.{name}", text)

    def take_back(self):
        """NetworkManager no longer wants to know."""
        self.refuse("AgentCanceled", "Taken back")
        if self.box:
            self.box.finish()
        if self.helper:
            self.helper.force_exit()


def keep(connection, setting, key, password):
    """Puts it into the keyring."""
    there = connection["connection"]
    Secret.password_store(
        PLACE, {"connection-uuid": there["uuid"], "setting-name": setting, "setting-key": key},
        Secret.COLLECTION_DEFAULT, f"Network secret for {there['id']}/{setting}/{key}", password,
        None, lambda _source, result: _done(Secret.password_store_finish, result))


def _done(finish, result):
    try:
        finish(result)
    except GLib.Error as error:
        print(f"zen-shell: the keyring: {error.message}", flush=True)


class Agent(Object):
    XML = f"""<interface name="{NM}.SecretAgent">
  <method name="GetSecrets">
    <arg name="connection" type="a{{sa{{sv}}}}" direction="in"/>
    <arg name="connection_path" type="o" direction="in"/>
    <arg name="setting_name" type="s" direction="in"/>
    <arg name="hints" type="as" direction="in"/>
    <arg name="flags" type="u" direction="in"/>
    <arg name="secrets" type="a{{sa{{sv}}}}" direction="out"/>
  </method>
  <method name="CancelGetSecrets">
    <arg name="connection_path" type="o" direction="in"/>
    <arg name="setting_name" type="s" direction="in"/>
  </method>
  <method name="SaveSecrets">
    <arg name="connection" type="a{{sa{{sv}}}}" direction="in"/>
    <arg name="connection_path" type="o" direction="in"/>
  </method>
  <method name="DeleteSecrets">
    <arg name="connection" type="a{{sa{{sv}}}}" direction="in"/>
    <arg name="connection_path" type="o" direction="in"/>
  </method>
</interface>"""

    def __init__(self):
        super().__init__(NMP + "/SecretAgent", SYSTEM)
        self.questions = {}  # (connection, setting) -> Question
        self.cancelled = set()  # connections whose question was cancelled: no word about those
        watch(SYSTEM, NM, self.register)

    @staticmethod
    def register():
        call(SYSTEM, NM, NMP + "/AgentManager", NM + ".AgentManager", "RegisterWithCapabilities",
             GLib.Variant("(su)", ("dev.atrium.Shell", 1)))  # 1: we understand a VPN's hints

    def GetSecrets(self, connection, path, setting, hints, flags):
        old = self.questions.get((path, setting))
        if old:
            old.take_back()
        self.cancelled.discard(path)
        invocation = self.invocation
        # (a question can be over at once, so it is entered here first)
        self.questions[path, setting] = None
        question = Question(connection, path, setting, hints, flags, invocation)
        if question.invocation:
            self.questions[path, setting] = question
        return self.LATER

    def CancelGetSecrets(self, path, setting):
        question = self.questions.get((path, setting))
        if question:
            question.take_back()

    def SaveSecrets(self, connection, _path):
        for setting, there in connection.items():
            if setting == "vpn":
                for key, value in there.get("secrets", {}).items():
                    if int(there.get("data", {}).get(key + "-flags", 0) or 0) == KEYRING:
                        keep(connection, setting, key, value)
                continue
            for key, value in there.items():
                flags = there.get(("wep-key" if key.startswith("wep-key") else key) + "-flags")
                if flags == KEYRING and isinstance(value, str):
                    keep(connection, setting, key, value)

    def DeleteSecrets(self, connection, _path):
        Secret.password_clear(PLACE, {"connection-uuid": connection["connection"]["uuid"]}, None,
                              lambda _source, result: _done(Secret.password_clear_finish, result))


# --- sign-in pages, and what failed --------------------------------------------------------

PORTAL = 2  # NM's Connectivity
WHY = {5: "It gave this computer no address.", 7: "The password is missing or wrong.",
       8: "It ended the connection.", 9: "It refused the connection.",
       10: "It refused the connection.", 11: "It didn't answer.",
       **dict.fromkeys((15, 16, 17), "It gave this computer no address."),
       53: "It isn't in reach.", 54: "The PIN is wrong."}
VPN_WHY = {6: "It didn't answer.", 9: "The password is missing.", 10: "It refused the sign-in."}
signing_in = None  # the notice about it
connecting = {}  # device -> (connection, its name), of the newest try


def look(there):
    """NetworkManager's properties, or those that changed."""
    global signing_in
    if "Connectivity" not in there:
        return
    if there["Connectivity"] == PORTAL and signing_in is None:
        def page(answer):
            address = answer.get("ConnectivityCheckUri", "")
            open_app(address if address.startswith("http")
                     else "http://connectivity-check.ubuntu.com/")

        signing_in = notify("Sign in to the network", "It has a page to sign in on first.",
                            "network-wireless-hotspot-symbolic",
                            (("default", "Open"), ("page", "Open the page")),
                            lambda _what: properties(SYSTEM, NM, NMP, NM, page))
    elif there["Connectivity"] != PORTAL and signing_in is not None:
        signing_in.close()
        signing_in = None


def device(path, values):
    """A device changed its state: new, old, why."""
    new, _old, why = values
    if new == 40:  # it begins: what is it called?
        connecting.pop(path, None)
        active_of(path)
    elif new == 120 and path in connecting:
        connection, name = connecting.pop(path)
        if connection not in agent.cancelled:
            notify(f"Couldn't connect to {name}", WHY.get(why, ""), "network-error-symbolic")


def active_of(path):
    def active(there):
        if there.get("ActiveConnection", "/") != "/":
            properties(SYSTEM, NM, there["ActiveConnection"], NM + ".Connection.Active", named)

    def named(there):
        if there:
            connecting[path] = there["Connection"], there["Id"]
    properties(SYSTEM, NM, path, NM + ".Device", active)


def vpn(path, values):
    state, why = values
    if state != 6 or why in (2, 11):  # (you ended it, or deleted it)
        return

    def named(there):
        if there and there["Connection"] not in agent.cancelled:
            notify(f"Couldn't connect to {there['Id']}", VPN_WHY.get(why, ""),
                   "network-vpn-error-symbolic")
    properties(SYSTEM, NM, path, NM + ".Connection.Active", named)


def start(app):
    global shell, agent
    shell, agent = app, Agent()
    changes(SYSTEM, NM, NMP, NM, look)
    watch(SYSTEM, NM, lambda: properties(SYSTEM, NM, NMP, NM, look))
    hear(SYSTEM, NM, NM + ".Device", "StateChanged", device)
    hear(SYSTEM, NM, NM + ".VPN.Connection", "VpnStateChanged", vpn)


WORDS = {}
