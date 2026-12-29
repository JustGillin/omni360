"""featured.json and ports.json, the Store's lists, read as one.

featured.json is what every Omni360 reads: the featured games (events and
rotation), the featured homebrew and the ports Install brings. Omni360 0.45.0
and older fetch it into a 64 KB buffer and keep their last copy when it's any
bigger, so it has to stay under that (featured.py check holds it to
FEATURED_BYTES). ports.json holds the lists they never read - pc_ports and
listed_ports - which newer apps fetch beside it.
"""
import json
import os

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..')
FEATURED = os.path.join(ROOT, 'featured.json')
PORTS = os.path.join(ROOT, 'ports.json')
PORTS_KEYS = ('pc_ports', 'listed_ports')


def load():
    """Both files' lists in one dict, as featured.json held them before ports.json."""
    with open(FEATURED, encoding='utf-8') as f:
        data = json.load(f)
    with open(PORTS, encoding='utf-8') as f:
        data.update(json.load(f))
    return data
