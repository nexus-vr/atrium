from indicators import Sign, follow


def create(bar):
    sign = Sign(lambda: bar.open_tab("wifi"))

    def show():
        names = [row["name"] for _uuid, row in bar.network.vpns() if row["on"]]
        sign.say("network-vpn-symbolic", "VPN: " + ", ".join(names) if names else "")
    follow(bar.network, show)
    return sign
