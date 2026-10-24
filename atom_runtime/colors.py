"""Color names accepted by the command line and the palette worker."""

import argparse
import re

THEME_ROLES = ("accent", "cool", "secondary", "theme")
NAMED_COLORS = {
    "red": "#ff0000",
    "blue": "#0000ff",
    "green": "#00ff00",
    "yellow": "#ffff00",
    "orange": "#ff8800",
    "purple": "#8000ff",
    "pink": "#ff69b4",
    "cyan": "#00ffff",
    "white": "#ffffff",
    "black": "#000000",
}
COLOR_ALIASES = {
    "красный": "red",
    "синий": "blue",
    "зелёный": "green",
    "зеленый": "green",
    "желтый": "yellow",
    "жёлтый": "yellow",
    "оранжевый": "orange",
    "фиолетовый": "purple",
    "розовый": "pink",
    "бирюзовый": "cyan",
    "голубой": "cyan",
    "белый": "white",
    "черный": "black",
    "чёрный": "black",
    "violet": "purple",
}


def color_value(value):
    value = value.strip().lower()
    value = NAMED_COLORS.get(COLOR_ALIASES.get(value, value), value)
    if value in THEME_ROLES:
        return value
    if re.fullmatch(r"#[0-9a-f]{3}", value):
        return "#" + "".join(channel * 2 for channel in value[1:])
    if re.fullmatch(r"#[0-9a-f]{6}", value):
        return value
    raise argparse.ArgumentTypeError(
        "цвет: red/blue/green…, красный/синий…, '#RRGGBB' или accent/cool/secondary"
    )


def next_theme_role(color):
    if color not in THEME_ROLES:
        return THEME_ROLES[0]
    return THEME_ROLES[(THEME_ROLES.index(color) + 1) % len(THEME_ROLES)]
