from indicators import Sign, follow


def create(bar):
    sign = Sign(lambda: bar.open_tab("quick"))
    follow(bar.airplane, lambda: sign.say("airplane-mode-symbolic",
                                          "Airplane mode is on" if bar.airplane.on() else ""))
    return sign
