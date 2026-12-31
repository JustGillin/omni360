"""Makes Omni360's built-in sound sets: Felt, Glass and Deep, 34 sounds each.

    python tools/make_ui_sounds.py                 Media/Sounds/{felt,glass,deep}.bin, which the XEX carries
    python tools/make_ui_sounds.py --wavs <folder>  the same sounds as WAVs, a folder a set - what a theme's
                                                    Sounds folder takes, so a place to start one of your own

Every sound is made here from sines and noise - struck bodies, breaths of air,
held voices and a room round them - so there are no recordings to license.
MOMENTS lists them in the order of UiSound.h's enum, with how loud each is
against A's. Needs numpy, and the Xbox 360 SDK (XEDK) for its xma2encode: a
pack holds XMA2, which the console's sound chip decodes, at about a tenth of
the size of PCM. UiSound.cpp reads the packs; WritePack below is their format.

Nobody can tell from numbers whether a sound is nice. Listen to the WAVs.
"""
import argparse
import math
import os
import re
import struct
import subprocess
import tempfile
import wave
from concurrent.futures import ProcessPoolExecutor, ThreadPoolExecutor

import numpy as np

SR = 48000
rng = np.random.default_rng(360)
STEPS = dict(C=0, D=2, E=4, F=5, G=7, A=9, B=11)

def hz(name):
    m = re.fullmatch(r'([A-G])([#b]?)(\d)', name)
    n = STEPS[m[1]] + (m[2] == '#') - (m[2] == 'b') + 12 * (int(m[3]) + 1)
    return 440.0 * 2 ** ((n - 69) / 12)

def cents(c): return 2 ** (c / 1200)
def t_(ms): return np.arange(int(ms * SR / 1000)) / SR

def lowpass(x, fc, order=2):
    f = np.fft.rfftfreq(len(x), 1 / SR)
    return np.fft.irfft(np.fft.rfft(x, axis=0) * (1 / (1 + (f / fc) ** (2 * order)) ** .5)[:, None], len(x), axis=0)

def bandnoise(n, lo, hi):
    x = rng.standard_normal((n + 2048, 2))
    f = np.fft.rfftfreq(len(x), 1 / SR)
    g = 1 / np.sqrt(1 + (f / hi) ** 4) * np.sqrt((f / lo) ** 4 / (1 + (f / lo) ** 4))
    y = np.fft.irfft(np.fft.rfft(x, axis=0) * g[:, None], len(x), axis=0)[:n]
    return y / (np.sqrt(np.mean(y ** 2)) + 1e-9)

def rise(n, ms):
    k = min(n, max(1, int(ms * SR / 1000)))
    e = np.ones(n); e[:k] = .5 - .5 * np.cos(np.pi * np.arange(k) / k)
    return e

def struck(f, d, table, attack, width, copies=1, spread=0.0):
    """A struck body: partials that each die at their own rate. d is the main one's time to fall to 1/e, in ms."""
    t = t_(min(d * 7 + 40, 5200)); out = np.zeros((len(t), 2))
    for ratio, gain, dec in table:
        fr = f * ratio
        if fr > 17000: continue
        env = gain * np.exp(-t * 1000 / (d * dec))
        for ch, side in ((0, -1), (1, 1)):
            for c in range(copies):
                off = side * width + (c - (copies - 1) / 2) * spread
                out[:, ch] += env * np.sin(2 * np.pi * fr * cents(off) * t + (c * 1.7)) / copies
    return out * rise(len(t), attack)[:, None]

def felt(f, d, b=1.0):
    x = struck(f, d, ((1, 1, 1), (2.002, .10, .6), (3.01, .05, .4), (4.0, .20 * b, .30), (6.8, .05 * b, .12), (9.9, .04 * b, .07)), 2.4, 1.6)
    n = min(len(x), int(.03 * SR)); t = np.arange(n) / SR
    x[:n] += bandnoise(n, 180, 1100) * (.10 * np.exp(-t / .005) * rise(n, 1.2))[:, None]
    return x

def glass(f, d, b=1.0):
    return struck(f, d, ((1, 1, 1), (2.0, .22, .8), (2.756, .30 * b, .5), (4.07, .10 * b, .35), (5.404, .14 * b, .26), (8.15, .04 * b, .12)), 1.1, 1.0, 2, 5.0)

def tok(f, d, b=1.0, frm=2.1):
    """A deep tap: the pitch falls onto its note in the first few ms."""
    t = t_(d * 7 + 40)
    ph = 2 * np.pi * np.cumsum(f * (1 + (frm - 1) * np.exp(-t / .0065))) / SR
    env = np.exp(-t * 1000 / d) * rise(len(t), 1.6)
    y = np.tanh(1.6 * np.sin(ph) * env) + .16 * np.sin(2 * ph) * env ** 1.5 + .05 * b * np.sin(3 * ph) * env ** 2
    x = np.stack([y, y], 1)
    n = min(len(x), int(.02 * SR)); tt = np.arange(n) / SR
    x[:n] += bandnoise(n, 900, 3200) * (.13 * b * np.exp(-tt / .0022) * rise(n, .6))[:, None]
    return x

def pop(f, d, b=1.0, frm=.5):
    """A light bubble: the pitch rises onto its note."""
    t = t_(d * 7 + 30)
    ph = 2 * np.pi * np.cumsum(f * (1 + (frm - 1) * np.exp(-t / .011))) / SR
    y = (np.sin(ph) + .12 * b * np.sin(2 * ph)) * np.exp(-t * 1000 / d) * rise(len(t), 3)
    return np.stack([y, y], 1)

def air(ms, f0, f1, width=.7, peak=.5):
    """A breath of air whose colour slides from f0 to f1; loudest at `peak` of the way."""
    n = int(ms * SR / 1000); W, H = 1024, 256
    x = rng.standard_normal((n + 2 * W, 2)); w = np.hanning(W)[:, None]; out = np.zeros_like(x)
    f = np.maximum(np.fft.rfftfreq(W, 1 / SR), 20)
    for i in range(0, len(x) - W, H):
        p = min(1, max(0, (i - W / 2) / n)); p = p * p * (3 - 2 * p)
        c = f0 * (f1 / f0) ** p
        g = np.exp(-.5 * (np.log2(f / c) / width) ** 2) / np.sqrt(c * width / 700)
        out[i:i + W] += np.fft.irfft(np.fft.rfft(x[i:i + W] * w, axis=0) * g[:, None], W, axis=0) * w
    out = out[W:W + n]; p = np.linspace(0, 1, n)
    env = np.where(p < peak, np.sin(np.pi / 2 * p / peak) ** 2, np.cos(np.pi / 2 * (p - peak) / (1 - peak)) ** 2)
    return out * env[:, None] * .5

def pad(notes, ms, att, rel, c0, c1, peak=.5):
    """Held warm voices whose brightness opens (or closes) from c0 to c1 Hz."""
    t = t_(ms); n = len(t); out = np.zeros((n, 2)); p = np.linspace(0, 1, n)
    cut = np.where(p < peak, c0 * (c1 / c0) ** np.sin(np.pi / 2 * p / peak), c1 * (c0 / c1) ** (.55 * (p - peak) / (1 - peak)))
    for name in notes:
        f = hz(name)
        for k, (det, pan) in enumerate(((-6, .2), (0, .5), (6.5, .8))):
            v = np.zeros(n); fk = f * cents(det); vib = .0009 * np.sin(2 * np.pi * (4.1 + .3 * k) * t + k)
            base = 2 * np.pi * fk * (t + np.cumsum(vib) / SR)
            for h in range(1, 15):
                if fk * h > 9000: break
                v += np.sin(h * base + k * 2.1 * h) / h ** 1.15 * np.exp(-(fk * h / cut) ** 1.6)
            out[:, 0] += v * np.cos(pan * np.pi / 2); out[:, 1] += v * np.sin(pan * np.pi / 2)
    env = rise(n, att); r = min(n, int(rel * SR / 1000))
    env[n - r:] *= (.5 + .5 * np.cos(np.pi * np.arange(r) / r)) ** 1.5
    return out * env[:, None] / (len(notes) * 2)

def sub(f0, f1, ms, peak=.5):
    """A low swell with enough upper body to hear on a TV's own speakers."""
    t = t_(ms); p = np.linspace(0, 1, len(t))
    ph = 2 * np.pi * np.cumsum(f0 * (f1 / f0) ** p) / SR
    env = np.where(p < peak, np.sin(np.pi / 2 * p / peak) ** 2, np.cos(np.pi / 2 * (p - peak) / (1 - peak)) ** 2)
    y = np.tanh(1.8 * np.sin(ph) * env) * .7 + .12 * np.sin(3 * ph) * env ** 2
    return np.stack([y, y], 1)

_ir = {}
def room(x, t60, wet, bright=1.0):
    """The space round a sound: noise dying away, high sounds first."""
    key = (t60, bright)
    if key not in _ir:
        n = int(t60 * 1.15 * SR); t = np.arange(n) / SR
        noise = np.random.default_rng(7).standard_normal((n, 2)); F = np.fft.rfft(noise, axis=0); f = np.fft.rfftfreq(n, 1 / SR)
        ir = np.zeros((n, 2)); edges = [90, 250, 600, 1400, 3200, 7000, 13000]
        for k, (lo, hi) in enumerate(zip(edges, edges[1:])):
            m = (f >= lo) & (f < hi)
            band = np.fft.irfft(F * m[:, None], n, axis=0)
            ir += band * np.exp(-6.9 * t / (t60 * (1, 1, .85, .62, .42, .26)[k] * (bright if k > 2 else 1)))[:, None] * (.8, 1, 1, .8, .5, .25)[k]
        ir *= rise(n, 7)[:, None]
        _ir[key] = ir / np.sqrt((ir ** 2).sum(0).mean())
    ir = _ir[key]; pre = int(.009 * SR); n = len(x) + len(ir) + pre
    N = 1 << (n - 1).bit_length()
    y = np.fft.irfft(np.fft.rfft(x, N, axis=0) * np.fft.rfft(ir, N, axis=0), N, axis=0)[:n - pre]
    out = np.zeros((n, 2)); out[:len(x)] = x; out[pre:] += wet * y
    return out

def weigh(x):
    """What an ear hears of it over a TV: the broadcast loudness curve, and little below 120 Hz."""
    f = np.fft.rfftfreq(len(x), 1 / SR) + 1e-6
    g = (1 + (10 ** .2 - 1) * (f / 1500) ** 2 / (1 + (f / 1500) ** 2)) * (f / 38) ** 2 / (1 + (f / 38) ** 2) * (f / 120) ** 2 / (1 + (f / 120) ** 2)
    return np.fft.irfft(np.fft.rfft(x, axis=0) * g[:, None], len(x), axis=0)

def loudness(x):
    w = int(.1 * SR); y = (weigh(np.vstack([x, np.zeros((w, 2))])) ** 2).sum(1)
    c = np.concatenate([[0], np.cumsum(y)]); m = (c[w:] - c[:-w]).max() / w
    return -.69 + 10 * np.log10(m + 1e-12)

def finish(x, db, cap):
    """Set to its loudness, with an end no longer than cap ms."""
    n = len(x); N = 1 << (n + SR // 2 - 1).bit_length()          # room for the filter's own tail, so none wraps round
    f = 1j * np.fft.rfftfreq(N, 1 / SR) / 45                     # nothing below 45 Hz, which only moves the cone
    x = np.fft.irfft(np.fft.rfft(x, N, axis=0) * (f * f / (f * f + 1.4142 * f + 1))[:, None], N, axis=0)[:n]
    x = x * 10 ** ((db - loudness(x)) / 20)
    loud = np.where(np.abs(x).max(1) > np.abs(x).max() * 10 ** (-44 / 20))[0]
    end = min(loud[-1] + int(.02 * SR), int(cap * SR / 1000), n)
    fade = int(end * (.45 if end >= int(cap * SR / 1000) else .15))
    x = x[:end].copy()
    x[-fade:] *= ((.5 + .5 * np.cos(np.pi * np.arange(fade) / fade)) ** 1.3)[:, None]
    x[:48] *= np.linspace(0, 1, 48)[:, None]
    return x

# name, group, what it is for, loudness against A's (dB)
MOMENTS = [
 ('move','Moving around','Moving to the next tile or row',-5),
 ('edge','Moving around','End of a list: nothing further that way',-8),
 ('tab','Moving around','LB and RB: next section or filter',-4),
 ('adjust','Moving around','A value one step up or down, like volume',-6),
 ('page','Moving around','To another page',-2),
 ('select','Pressing buttons','A',0),
 ('back','Pressing buttons','B',0),
 ('on','Pressing buttons','A switch turned on',0),
 ('off','Pressing buttons','A switch turned off',-1),
 ('mark','Pressing buttons','Added to favourites, a collection or the wishlist',1),
 ('unmark','Pressing buttons','Taken off again',-1),
 ('denied','Pressing buttons','That button can\'t be used right now',-1),
 ('open','Opening and closing','A menu or question opens',-1),
 ('close','Opening and closing','It closes',-3),
 ('game','Opening and closing','A tile grows into its game page',3),
 ('game-close','Opening and closing','The page shrinks back into its tile',1),
 ('zoom-out','Opening and closing','Home zooms out to show every page',1),
 ('zoom-in','Opening and closing','And back in',1),
 ('grab','Edit Home','Picking up a tile or widget',-1),
 ('drop','Edit Home','Putting it down',0),
 ('delete','Edit Home','Something deleted',1),
 ('toast','Notices','A notice in the corner',1),
 ('success','Notices','Something worked',3),
 ('error','Notices','Something went wrong',2),
 ('warning','Notices','Asking first, before something that can\'t be undone',2),
 ('connect','Notices','A USB drive or disc goes in',2),
 ('disconnect','Notices','It comes out',1),
 ('queued','Downloads','Added to the Queue',2),
 ('ready','Downloads','A game is ready to play',5),
 ('startup','Big moments','Omni360 starts',6),
 ('welcome','Big moments','Someone picks their profile',4),
 ('launch','Big moments','A game starts',7),
 ('sleep','Big moments','Night mode begins',1),
 ('shutdown','Big moments','Turning off or restarting',4),
]
DB = {m[0]: m[3] for m in MOMENTS}
BASE = -21.0   # A's loudness; everything else is set against it

# The longest each may be, in ms: a press is over before the next one, only the big moments linger.
CAP = {'Moving around': 420, 'Pressing buttons': 650, 'Opening and closing': 1150, 'Edit Home': 700, 'Notices': 1500, 'Downloads': 1500, 'Big moments': 3400}
CAPS = {m[0]: CAP[m[1]] for m in MOMENTS}
CAPS.update(ready=2700, welcome=2200, shutdown=2500, sleep=3000, launch=1800)

DRY, ROOM, HALL, BIG = (.16, .10), (.38, .17), (1.5, .26), (2.8, .36)

def mix(space, *layers):
    end = max(int(s * SR / 1000) + len(x) for s, x, g, p in layers); out = np.zeros((end, 2))
    for s, x, g, p in layers:
        i = int(s * SR / 1000); a = (p + 1) * np.pi / 4
        out[i:i + len(x)] += x * g * np.array([np.cos(a), np.sin(a)]) * 1.414
    return room(out, *space)

def voice(ins, reg=1.0):
    """n(start, note, fall ms, how hard, how bright, side)"""
    return lambda s, note, d, v=1.0, b=1.0, pan=0.0, **k: (s, ins(hz(note), d, b, **k), v, pan)
def A(s, *a, g=1.0, pan=0.0, **k): return (s, air(*a, **k), g, pan)
def P(s, *a, g=1.0, **k): return (s, pad(*a, **k), g, 0.0)
def S(s, *a, g=1.0, **k): return (s, sub(*a, **k), g, 0.0)
F, G, T, O = voice(felt), voice(glass), voice(tok), voice(pop)

# ---- Felt: soft mallets in a small wooden room. In D, open and warm.
FELT = {
 'move':      lambda: mix(DRY, F(0,'D5',24,1,.5)),
 'edge':      lambda: mix(DRY, F(0,'A3',26,1,.1), T(0,'D3',22,.3,.2)),
 'tab':       lambda: mix(DRY, F(0,'A4',26,.55,.4), F(34,'E5',40,1,.6)),
 'adjust':    lambda: mix(DRY, F(0,'A5',14,1,.8)),
 'page':      lambda: mix(ROOM, A(0,230,500,1700,g=.30,peak=.42), F(28,'D4',70,.6,.3,-.3), F(74,'A4',90,.8,.4,.3)),
 'select':    lambda: mix(ROOM, F(0,'A4',34,.55,.5), F(32,'D5',85,1,.8)),
 'back':      lambda: mix(ROOM, F(0,'D4',40,.7,.3), F(30,'A3',85,1,.2)),
 'on':        lambda: mix(ROOM, F(0,'D5',38,.7,.6), F(58,'A5',105,1,.8)),
 'off':       lambda: mix(ROOM, F(0,'A5',34,.6,.5), F(58,'D5',80,1,.3)),
 'mark':      lambda: mix((.7,.22), F(0,'F#5',50,.7,.7), F(62,'B5',130,.9,.9), G(100,'F#6',110,.20,.4,.35)),
 'unmark':    lambda: mix(ROOM, F(0,'B4',40,.7,.3), F(62,'F#4',75,1,.2)),
 'denied':    lambda: mix(DRY, F(0,'E4',28,.9,.1), T(0,'E3',22,.25,.1), F(88,'E4',34,.75,.1)),
 'open':      lambda: mix(ROOM, A(0,170,600,1900,g=.20,peak=.4), F(6,'E5',44,.7,.6), F(48,'A5',95,.9,.8)),
 'close':     lambda: mix(ROOM, A(0,160,1700,500,g=.18,peak=.3), F(0,'A5',34,.55,.5), F(42,'E5',70,.9,.3)),
 'game':      lambda: mix((1.0,.26), A(0,430,420,2600,g=.42,peak=.55), F(0,'D4',160,.7,.4,-.4), F(56,'A4',180,.75,.5,-.15), F(112,'D5',210,.85,.7,.15), F(178,'F#5',330,1,.9,.35)),
 'game-close':lambda: mix((.7,.22), A(0,330,2300,420,g=.36,peak=.32), F(0,'F#5',70,.7,.5,.3), F(46,'D5',90,.75,.4,.1), F(96,'A4',150,1,.25,-.2)),
 'zoom-out':  lambda: mix((.8,.24), A(0,360,2400,480,g=.34,peak=.45), F(0,'A5',60,.55,.5,.4), F(62,'E5',80,.65,.4,0), F(130,'A4',170,.95,.3,-.3)),
 'zoom-in':   lambda: mix((.8,.24), A(0,360,480,2400,g=.34,peak=.55), F(0,'A4',80,.6,.3,-.3), F(62,'E5',80,.7,.5,0), F(130,'A5',170,.9,.8,.3)),
 'grab':      lambda: mix(DRY, O(0,'D5',46,1,.6), F(0,'D5',26,.4,.9)),
 'drop':      lambda: mix(ROOM, T(0,'D3',52,.8,.35), F(4,'A4',55,.6,.4)),
 'delete':    lambda: mix(ROOM, A(0,300,1900,260,g=.40,peak=.2), F(0,'A4',50,.7,.25), F(70,'E4',60,.75,.2), F(148,'A3',130,1,.1)),
 'toast':     lambda: mix((.8,.22), F(0,'A5',90,.7,.7), F(96,'E6',190,.7,.6), G(96,'E6',150,.12,.3)),
 'success':   lambda: mix((1.0,.25), F(0,'D5',110,.75,.6,-.2), F(82,'F#5',130,.85,.7,0), F(164,'A5',300,1,.9,.2)),
 'error':     lambda: mix((.7,.20), F(0,'F4',130,.95,.3), T(0,'F3',60,.18,.1), F(150,'D4',250,1,.2), T(150,'D3',90,.18,.1)),
 'warning':   lambda: mix((.8,.22), F(0,'G4',120,.85,.4), F(0,'D5',110,.4,.4), F(170,'A4',260,1,.5), F(170,'E5',230,.45,.5)),
 'connect':   lambda: mix(ROOM, T(0,'D3',34,.45,.5), F(18,'D5',55,.8,.6), F(104,'G5',150,1,.8)),
 'disconnect':lambda: mix(ROOM, F(0,'G5',50,.75,.5), F(88,'D5',120,1,.3), T(96,'D3',36,.35,.3)),
 'queued':    lambda: mix((.6,.20), F(0,'D5',60,.75,.6,.25), F(72,'A4',70,.75,.4,-.1), F(156,'E5',190,1,.8,0), T(156,'A2',60,.28,.1)),
 'ready':     lambda: mix((1.8,.30), F(0,'A4',220,.7,.5,-.35), F(118,'D5',260,.8,.6,-.1), F(236,'E5',300,.85,.7,.15), F(372,'A5',620,1,.9,.35), G(372,'A6',420,.10,.3,.2), P(180,['D4','A4'],1150,260,800,500,1300,g=.22)),
 'startup':   lambda: mix(BIG, P(0,['D3','A3','E4','F#4'],2450,520,1400,320,2300,g=.75,peak=.42), S(0,55,73.4,1500,g=.32,peak=.45), F(300,'A4',380,.55,.5,-.4), F(500,'D5',420,.62,.6,-.15), F(700,'E5',460,.68,.7,.15), F(960,'A5',900,.85,.9,.35), G(960,'A6',650,.09,.3,.3)),
 'welcome':   lambda: mix((1.5,.28), F(0,'D5',170,.75,.6,-.3), F(96,'A5',210,.8,.7,.1), F(210,'F#5',430,1,.8,.3), P(40,['D4','A4','F#4'],1100,240,780,450,1500,g=.32)),
 'launch':    lambda: mix((1.7,.28), F(0,'D4',80,.5,.6), A(0,560,260,3800,g=.55,peak=.60,width=.8), S(0,55,98,660,g=.62,peak=.50), P(0,['D3','A3','D4','E4'],1300,270,900,350,3000,g=.72,peak=.27), T(336,'D3',210,.55,.4), F(336,'D4',400,.6,.6,-.35), F(348,'A4',440,.62,.7,-.1), F(360,'D5',480,.7,.8,.15), F(380,'A5',540,.6,.9,.35)),
 'sleep':     lambda: mix((2.4,.34), F(0,'A5',240,.6,.4,.35), F(230,'E5',280,.65,.3,.1), F(480,'D5',320,.7,.2,-.1), F(780,'A4',560,.8,.1,-.3), P(0,['D3','A3'],1700,350,1200,900,280,g=.42,peak=.25)),
 'shutdown':  lambda: mix((2.0,.30), F(0,'A5',160,.7,.6,.35), F(120,'E5',180,.75,.5,.1), F(240,'D5',210,.8,.4,-.1), F(380,'A4',420,.9,.3,-.3), T(380,'D3',160,.35,.1), P(0,['D3','A3','E4'],1350,120,1050,1700,260,g=.55,peak=.15), A(120,700,2000,240,g=.22,peak=.3)),
}

# ---- Glass: clear, airy and bright, with a long shimmer. In E.
GLASS = {
 'move':      lambda: mix((.3,.14), G(0,'B5',26,1,.35)),
 'edge':      lambda: mix(DRY, G(0,'E4',26,1,.1)),
 'tab':       lambda: mix((.4,.16), G(0,'F#6',34,.8,.4), A(0,70,3000,5200,g=.10,width=.5)),
 'adjust':    lambda: mix(DRY, G(0,'E6',15,1,.5)),
 'page':      lambda: mix((.7,.24), A(0,260,1400,5200,g=.30,peak=.45,width=.6), G(40,'B5',90,.6,.4,-.3), G(84,'F#6',110,.55,.4,.3)),
 'select':    lambda: mix((.6,.20), G(0,'E6',90,1,.8), G(0,'B5',60,.45,.4)),
 'back':      lambda: mix((.5,.18), G(0,'G#5',60,.65,.3), G(36,'E5',110,1,.3)),
 'on':        lambda: mix((.6,.20), G(0,'B5',50,.7,.5), G(54,'E6',130,1,.8)),
 'off':       lambda: mix((.5,.18), G(0,'E6',45,.65,.4), G(54,'B5',95,1,.2)),
 'mark':      lambda: mix((1.1,.28), G(0,'E6',70,.7,.6,-.2), G(48,'G#6',90,.75,.6,.1), G(96,'B6',190,.8,.6,.35)),
 'unmark':    lambda: mix((.6,.20), G(0,'G#6',50,.6,.3), G(60,'E6',90,.8,.2)),
 'denied':    lambda: mix(DRY, G(0,'D#5',34,.9,.15), G(76,'D#5',40,.75,.15), A(0,40,1800,1400,g=.12)),
 'open':      lambda: mix((.8,.24), A(0,190,2000,5600,g=.22,peak=.4,width=.6), G(8,'F#5',70,.7,.5), G(8,'B5',90,.6,.5), G(52,'E6',130,.7,.7)),
 'close':     lambda: mix((.5,.18), A(0,160,5000,1600,g=.18,peak=.3,width=.6), G(0,'E6',50,.55,.4), G(40,'B5',90,.9,.2)),
 'game':      lambda: mix((1.6,.32), A(0,460,900,7000,g=.42,peak=.58,width=.7), G(0,'E5',220,.7,.5,-.4), G(44,'B5',240,.7,.6,-.15), G(88,'F#6',270,.65,.6,.1), G(150,'G#6',420,.75,.7,.35)),
 'game-close':lambda: mix((1.0,.26), A(0,350,6200,900,g=.36,peak=.3,width=.7), G(0,'G#6',90,.6,.4,.35), G(40,'F#6',110,.6,.4,.1), G(84,'B5',200,.95,.3,-.25)),
 'zoom-out':  lambda: mix((1.3,.30), A(0,380,6000,1000,g=.34,peak=.45,width=.6), G(0,'B6',80,.45,.3,.4), G(54,'F#6',100,.55,.4,.1), G(112,'B5',240,.9,.4,-.3)),
 'zoom-in':   lambda: mix((1.3,.30), A(0,380,1000,6000,g=.34,peak=.55,width=.6), G(0,'B5',100,.65,.3,-.3), G(54,'F#6',110,.6,.4,0), G(112,'B6',210,.6,.5,.35)),
 'grab':      lambda: mix((.4,.16), O(0,'E6',40,.6,.5), G(0,'B5',50,.7,.7)),
 'drop':      lambda: mix((.5,.20), G(0,'E5',70,1,.9), T(0,'E3',34,.35,.6)),
 'delete':    lambda: mix((1.0,.26), A(0,360,6000,700,g=.46,peak=.18,width=.8), G(0,'F#6',60,.5,.8,.35), G(58,'D#6',60,.5,.8,-.3), G(104,'B5',80,.6,.5,.15), G(160,'E5',160,.8,.2,-.1)),
 'toast':     lambda: mix((1.3,.28), G(0,'B5',140,.7,.5,-.15), G(104,'F#6',280,.8,.5,.2)),
 'success':   lambda: mix((1.5,.30), G(0,'E6',130,.75,.5,-.25), G(74,'G#6',150,.75,.5,0), G(148,'B6',360,.8,.6,.25)),
 'error':     lambda: mix((.9,.24), G(0,'G5',150,.9,.25), G(140,'D#5',300,1,.25), G(140,'E4',220,.3,.1)),
 'warning':   lambda: mix((1.2,.28), G(0,'A5',160,.8,.5,-.15), G(0,'E6',130,.4,.3), G(180,'B5',320,.95,.5,.15), G(180,'F#6',250,.45,.3)),
 'connect':   lambda: mix((.8,.24), T(0,'E3',24,.4,1), G(16,'B5',70,.7,.6), G(92,'E6',200,1,.7)),
 'disconnect':lambda: mix((.7,.22), G(0,'E6',60,.7,.5), G(84,'B5',150,1,.3), T(92,'E3',26,.35,.7)),
 'queued':    lambda: mix((1.0,.26), G(0,'F#6',70,.65,.5,.3), G(62,'B5',90,.75,.4,-.15), G(140,'G#6',250,.8,.6,.1), T(140,'E3',40,.22,.4)),
 'ready':     lambda: mix((2.4,.34), G(0,'B5',300,.7,.5,-.35), G(92,'E6',320,.75,.5,-.1), G(184,'F#6',360,.75,.5,.15), G(300,'B6',700,.75,.6,.35), G(300,'E6',600,.5,.4), P(120,['E4','B4','F#5'],1300,300,900,900,3200,g=.24)),
 'startup':   lambda: mix(BIG, P(0,['E3','B3','F#4','G#4','B4'],2500,480,1500,600,4600,g=.62,peak=.45), A(0,1300,700,6500,g=.30,peak=.7,width=.8), G(260,'B5',480,.5,.4,-.45), G(400,'E6',520,.55,.5,-.15), G(540,'F#6',560,.55,.5,.15), G(700,'G#6',640,.55,.5,-.3), G(900,'B6',980,.65,.6,.35), S(0,61.7,82.4,1500,g=.22,peak=.5)),
 'welcome':   lambda: mix((2.0,.32), G(0,'E6',220,.7,.5,-.3), G(80,'B6',240,.55,.5,.2), G(176,'G#6',520,.85,.6,.3), P(40,['E4','B4','G#4'],1150,220,850,800,3400,g=.30)),
 'launch':    lambda: mix((1.9,.34), G(0,'E5',100,.45,.6), A(0,600,520,8500,g=.60,peak=.60,width=.9), P(0,['E3','B3','E4','F#4','B4'],1350,270,950,500,6000,g=.68,peak=.27), S(0,55,82.4,680,g=.45,peak=.50), G(340,'E5',460,.6,.7,-.4), G(352,'B5',500,.6,.7,-.1), G(364,'F#6',540,.5,.7,.15), G(386,'B6',620,.5,.8,.4), T(340,'E3',140,.35,.5)),
 'sleep':     lambda: mix(BIG, G(0,'B6',300,.45,.2,.4), G(250,'G#6',340,.5,.2,.1), G(520,'F#6',380,.55,.15,-.1), G(840,'B5',640,.8,.1,-.35), P(0,['E3','B3','F#4'],1800,350,1300,1600,350,g=.36,peak=.25)),
 'shutdown':  lambda: mix((2.6,.34), G(0,'B6',200,.5,.5,.4), G(100,'F#6',220,.6,.4,.1), G(200,'E6',250,.65,.3,-.1), G(330,'B5',560,.9,.25,-.35), P(0,['E3','B3','F#4'],1450,100,1150,3000,350,g=.46,peak=.15), A(60,820,6000,500,g=.30,peak=.25,width=.8)),
}

# ---- Deep: low, tight and quiet; more tap than tune. In G, open fifths.
DEEP = {
 'move':      lambda: mix(DRY, T(0,'G4',16,1,.6)),
 'edge':      lambda: mix(DRY, T(0,'G2',26,1,.2)),
 'tab':       lambda: mix(DRY, T(0,'D4',16,.8,.7), T(46,'G4',20,1,.7)),
 'adjust':    lambda: mix(DRY, T(0,'D5',8,1,1)),
 'page':      lambda: mix(ROOM, A(0,210,260,900,g=.62,peak=.4,width=.9), T(20,'G3',46,.7,.4)),
 'select':    lambda: mix(DRY, T(0,'G3',34,1,.9), O(6,'G4',34,.35,.4)),
 'back':      lambda: mix(DRY, T(0,'D3',58,1,.4,frm=1.7)),
 'on':        lambda: mix(DRY, T(0,'G3',22,.75,.7), T(70,'D4',44,1,.9)),
 'off':       lambda: mix(DRY, T(0,'D4',20,.7,.6), T(70,'G3',44,1,.4)),
 'mark':      lambda: mix(ROOM, T(0,'G3',28,.7,.6), O(52,'D5',62,.7,.6), O(100,'G5',80,.5,.6)),
 'unmark':    lambda: mix(DRY, O(0,'D5',36,.5,.4), T(60,'G3',50,1,.3)),
 'denied':    lambda: mix(DRY, T(0,'G#2',34,1,.35), T(92,'G#2',40,.85,.35)),
 'open':      lambda: mix(ROOM, A(0,150,300,1300,g=.42,peak=.45,width=.9), T(0,'G3',30,.7,.5), O(38,'D4',70,.9,.5)),
 'close':     lambda: mix(DRY, A(0,130,1200,300,g=.36,peak=.25,width=.9), T(8,'D3',50,1,.3)),
 'game':      lambda: mix((.9,.24), A(0,400,200,1900,g=.72,peak=.6,width=1), S(0,73.4,98,430,g=.55,peak=.6), T(0,'G2',90,.6,.5), O(150,'D4',150,.6,.5,-.25), O(196,'G4',210,.65,.6,.25)),
 'game-close':lambda: mix((.6,.20), A(0,310,1700,200,g=.62,peak=.3,width=1), O(0,'G4',60,.5,.4,.25), T(110,'G2',120,1,.35)),
 'zoom-out':  lambda: mix((.7,.22), A(0,360,1800,220,g=.72,peak=.45,width=1), S(0,110,65.4,420,g=.5,peak=.5), T(190,'G2',90,.5,.3)),
 'zoom-in':   lambda: mix((.7,.22), A(0,360,220,1800,g=.72,peak=.55,width=1), S(0,65.4,110,420,g=.5,peak=.55), T(190,'D3',80,.5,.6)),
 'grab':      lambda: mix(DRY, O(0,'G4',34,1,.6,frm=.4), T(0,'G3',14,.35,1)),
 'drop':      lambda: mix(ROOM, T(0,'G2',74,1,.8,frm=2.6)),
 'delete':    lambda: mix(ROOM, A(0,280,1500,160,g=.7,peak=.15,width=1), T(0,'D4',26,.55,.7), T(64,'G3',34,.65,.5), T(136,'G2',110,1,.3)),
 'toast':     lambda: mix(ROOM, O(0,'D4',62,.8,.4), O(92,'G4',120,1,.5)),
 'success':   lambda: mix((.8,.22), T(0,'G3',50,.7,.5,-.15), O(78,'D4',90,.8,.5,0), O(156,'G4',220,1,.6,.15)),
 'error':     lambda: mix(ROOM, T(0,'A#2',90,1,.4), O(0,'A#3',70,.35,.2), T(150,'G2',170,1,.3), O(150,'G3',120,.35,.2)),
 'warning':   lambda: mix((.7,.20), T(0,'C3',70,.9,.6), O(0,'C4',90,.5,.3), T(180,'D3',90,1,.6), O(180,'D4',200,.6,.4)),
 'connect':   lambda: mix(ROOM, T(0,'G2',30,.8,1), T(74,'D3',34,.8,.8), O(112,'G4',110,.7,.5)),
 'disconnect':lambda: mix(ROOM, O(0,'G4',40,.6,.4), T(66,'D3',34,.8,.6), T(136,'G2',74,1,.4)),
 'queued':    lambda: mix(ROOM, O(0,'G4',40,.65,.5,.2), O(66,'D4',44,.7,.4,-.1), T(144,'G2',100,1,.6), O(150,'G3',110,.45,.4)),
 'ready':     lambda: mix((1.4,.26), T(0,'G2',130,.7,.4), O(0,'G3',160,.6,.4,-.3), O(130,'D4',190,.75,.5,-.1), O(260,'A4',230,.75,.5,.15), O(390,'D5',430,.85,.6,.3), P(140,['G3','D4'],1150,280,820,320,900,g=.34)),
 'startup':   lambda: mix(BIG, S(0,49,98,1350,g=.75,peak=.55), P(0,['G2','D3','G3','A3'],2400,560,1400,220,1500,g=.95,peak=.42), A(0,900,180,1500,g=.42,peak=.75,width=1), T(620,'G2',260,.7,.5), O(620,'D4',360,.42,.4,-.3), O(780,'A4',420,.45,.5,.05), O(960,'D5',720,.5,.6,.3)),
 'welcome':   lambda: mix((1.2,.24), T(0,'G2',110,.7,.5), O(0,'G3',130,.6,.4,-.2), O(112,'D4',170,.75,.5,.05), O(224,'B4',360,.9,.6,.25), P(20,['G3','D4','B3'],1000,220,740,300,950,g=.42)),
 'launch':    lambda: mix((1.6,.28), T(0,'G3',50,.5,.8), A(0,540,120,2600,g=.85,peak=.64,width=1.1), S(0,41.2,98,620,g=.95,peak=.58), P(0,['G2','D3','G3','D4'],1250,280,850,200,2000,g=.8,peak=.28), T(348,'G2',280,1.15,1,frm=3.2), T(350,'D3',220,.5,.7), O(362,'D4',400,.4,.5,-.3), O(376,'G4',460,.4,.6,.3)),
 'sleep':     lambda: mix((2.0,.30), O(0,'D5',200,.45,.2,.3), O(230,'A4',240,.55,.2,.1), O(480,'D4',300,.7,.2,-.1), T(800,'G2',330,.8,.1), P(0,['G2','D3'],1700,350,1200,650,200,g=.6,peak=.25)),
 'shutdown':  lambda: mix((1.6,.26), S(0,98,41.2,1100,g=.8,peak=.22), P(0,['G2','D3','G3'],1250,90,1000,1200,180,g=.8,peak=.12), A(0,760,1900,140,g=.5,peak=.18,width=1), O(0,'D4',120,.45,.4,.2), O(130,'G3',160,.55,.3,-.1), T(300,'G2',300,1,.3)),
}
SETS = {'felt': FELT, 'glass': GLASS, 'deep': DEEP}


def make(job):
    s, name = job
    global rng
    rng = np.random.default_rng(sum(map(ord, s + name)))  # the same noise every time it's made
    return s, name, finish(SETS[s][name](), BASE + DB[name], CAPS[name])


def pcm(x):
    """16-bit, with a whole number of XMA's 128-sample subframes, which is all a voice can be told to play."""
    x = np.vstack([x, np.zeros((-len(x) % 128, 2))])
    return (np.clip(x, -1, 1) * 32767).round().astype('<i2')


def write_wav(path, samples):
    with wave.open(path, 'wb') as w:
        w.setnchannels(2)
        w.setsampwidth(2)
        w.setframerate(SR)
        w.writeframes(samples.tobytes())


def encode(job):
    """A WAV's XMA2 data and how many samples it decodes to."""
    wav, encoder = job
    xma = wav[:-4] + '.xma'
    # One block a sound (128 KB is more than any needs), and no loop.
    r = subprocess.run([encoder, wav, '/TargetFile', xma, '/Quality', '70', '/BlockSize', '128', '/UseLoopPoints'],
                       capture_output=True, text=True)
    if r.returncode or not os.path.exists(xma):
        raise SystemExit('%s: %s%s' % (wav, r.stdout, r.stderr))
    d, i, out = open(xma, 'rb').read(), 12, {}
    while i + 8 <= len(d):
        size = struct.unpack('<I', d[i + 4:i + 8])[0]
        out[d[i:i + 4]] = d[i + 8:i + 8 + size]
        i += 8 + size + (size & 1)
    f = struct.unpack('<HHIIHHHHIIIIIIIBBH', out[b'fmt '][:52])
    tag, channels, rate, streams, encoded, block, play, loop, version, blocks = f[0], f[1], f[2], f[7], f[9], f[10], f[12], f[15], f[16], f[17]
    assert (tag, channels, rate, streams, loop, version, blocks) == (0x166, 2, SR, 1, 0, 4, 1), (wav, f)
    assert len(out[b'data']) % 2048 == 0 and play % 128 == 0, (wav, f)
    return out[b'data'], play, encoded


def write_pack(path, sounds):
    """"OSND", version 1, how many; then a line each - its name in 16 bytes,
    where its data starts, its bytes, the samples to play and the samples it
    decodes to. All big-endian, as the console reads it, with each one's data
    on a 2048-byte boundary of the file, as its decoder needs."""
    at = (12 + 32 * len(sounds) + 2047) // 2048 * 2048
    table, body = struct.pack('>4sII', b'OSND', 1, len(sounds)), b''
    for name, (data, play, encoded) in sounds:
        table += struct.pack('>16sIIII', name.encode(), at + len(body), len(data), play, encoded)
        body += data
    with open(path, 'wb') as f:
        f.write(table.ljust(at, b'\0') + body)
    return at + len(body)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--wavs', metavar='FOLDER', help='write WAVs there instead of the packs')
    args = ap.parse_args()
    names = [m[0] for m in MOMENTS]
    for s, d in SETS.items():
        assert set(d) == set(names), (s, set(d) ^ set(names))
    # The longest first, so no worker is left with one at the end.
    jobs = sorted(((s, n) for s in SETS for n in names), key=lambda j: -CAPS[j[1]])
    with ProcessPoolExecutor(min(10, os.cpu_count() or 4)) as ex:
        made = {(s, n): x for s, n, x in ex.map(make, jobs)}
    for (s, n), x in made.items():
        assert np.abs(x).max() < .99 and np.abs(x[0]).max() < 1e-3 and np.abs(x[-1]).max() < 1e-3, (s, n)

    out = args.wavs or tempfile.mkdtemp(prefix='omni360-sounds-')
    for s in SETS:
        os.makedirs(os.path.join(out, s), exist_ok=True)
        for n in names:
            write_wav(os.path.join(out, s, n + '.wav'), pcm(made[s, n]))
    if args.wavs:
        print('%d sounds in %s' % (len(made), out))
        return
    encoder = os.path.join(os.environ['XEDK'], 'bin', 'win32', 'xma2encode.exe')
    folder = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), 'Media', 'Sounds')
    os.makedirs(folder, exist_ok=True)
    for s in SETS:
        with ThreadPoolExecutor(8) as ex:
            data = list(ex.map(encode, [(os.path.join(out, s, n + '.wav'), encoder) for n in names]))
        size = write_pack(os.path.join(folder, s + '.bin'), list(zip(names, data)))
        print('%-6s %2d sounds, %4.1f s, %3d KB' % (s, len(names), sum(d[1] for d in data) / SR, size // 1024))


if __name__ == '__main__':
    main()
