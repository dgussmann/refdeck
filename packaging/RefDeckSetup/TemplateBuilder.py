# RefDeck Setup - template builder.
# Builds tracks and device chains in the open Live Set from a JSON spec, one small step per display tick
# so Live stays responsive and each loaded device has appeared before its parameters are set.
#
# Spec (setup-command.json: {"action": "build", "seq": ..., "phase": "tracks" | "groups", "spec": {...}}):
#   tracks:  [{"name", "type": "audio"|"midi", "color": int, "devices": [Dev]}]   created in order (phase "tracks")
#   groups:  [{"name", "color", "devices": [Dev]}]   applied to existing group tracks found by name (phase "groups")
#   returns: [{"name", "devices": [Dev]}]   existing return tracks, in order; their devices are replaced
#   master:  {"devices": [Dev]}             the master's devices are replaced
#   deleteOthers: true                      phase "tracks": remove the tracks that were there before
# Dev: {"device": "Utility", "params": {"Gain": -6, "Mono": true}}  (a Live audio effect)
#      {"plugin": "Pro-Q 4"}  /  {"plugin": "RefDeck Send", "off": true}
# Parameter values are what Live displays: numbers (dB, Hz, ms, %), names for choices, true/false for switches.

import json
import os
import re
import time

import Live


def _num(text):
    """'-3.0 dB' -> -3.0, '1.20 kHz' -> 1200, '50 %' -> 50, 'inf' -> None"""
    if text is None:
        return None
    t = text.strip()
    if "inf" in t:
        return -1e9 if t.startswith("-") else 1e9
    m = re.search(r"-?\d+(\.\d+)?", t)
    if not m:
        return None
    v = float(m.group(0))
    if re.search(r"\d\s*k(Hz)?\b", t) or t.endswith("k"):
        v *= 1000.0
    return v


class TemplateBuilder(object):
    def __init__(self, surface, log_path):
        self.s = surface
        self.log_path = log_path
        self.queue = []
        self.wait = None          # (track, device count before, ticks waited, dev spec)
        self.log = {"loaded": [], "failed": [], "params": {}, "paramErrors": []}
        self.message = ""
        self.active = False
        self._items = {}

    # ------------------------------------------------------------------ setup
    def start(self, cmd):
        spec = cmd.get("spec", {})
        phase = cmd.get("phase", "tracks")
        song = self.s.song()
        self.queue = []
        self.log = {"loaded": [], "failed": [], "params": {}, "paramErrors": [], "phase": phase}
        if phase == "tracks":
            before = len(song.tracks)
            for t in spec.get("tracks", []):
                self.queue.append(("create", t))
            if spec.get("deleteOthers"):
                self.queue.append(("delete_first", before))
            for i, r in enumerate(spec.get("returns", [])):
                self.queue.append(("return", (i, r)))
            if "master" in spec:
                self.queue.append(("master", spec["master"]))
        elif phase == "groups":
            for g in spec.get("groups", []):
                self.queue.append(("group", g))
        self.active = True
        self.message = "Building (%s)..." % phase
        try:
            with open(self.log_path.replace(".json", "-status.txt"), "w") as f:
                f.write(self.message + "\n")
        except Exception:
            pass

    # ------------------------------------------------------------------ per tick
    def step(self):
        if not self.active:
            return
        if self.wait is not None:
            self._check_wait()
            return
        if not self.queue:
            self._finish()
            return
        kind, arg = self.queue.pop(0)
        song = self.s.song()
        try:
            if kind == "create":
                idx = len(song.tracks)
                if arg.get("type") == "midi":
                    song.create_midi_track(idx)
                else:
                    song.create_audio_track(idx)
                t = song.tracks[idx]
                t.name = arg["name"]
                if "color" in arg:
                    t.color_index = int(arg["color"])
                self._queue_devices(t, arg.get("devices", []))
            elif kind == "delete_first":
                for _ in range(int(arg)):
                    if len(song.tracks) > 1:
                        song.delete_track(0)
            elif kind == "return":
                i, r = arg
                if i < len(song.return_tracks):
                    t = song.return_tracks[i]
                    if r.get("name"):
                        t.name = r["name"]
                    for k in reversed(range(len(t.devices))):
                        t.delete_device(k)
                    self._queue_devices(t, r.get("devices", []))
            elif kind == "master":
                t = song.master_track
                for k in reversed(range(len(t.devices))):
                    t.delete_device(k)
                self._queue_devices(t, arg.get("devices", []))
            elif kind == "group":
                t = None
                for tr in song.tracks:
                    if getattr(tr, "is_foldable", False) and tr.name.strip().lower() == arg["name"].strip().lower():
                        t = tr
                        break
                if t is None:
                    self.log["failed"].append("group not found: " + arg["name"])
                else:
                    if "color" in arg:
                        t.color_index = int(arg["color"])
                    self._queue_devices(t, arg.get("devices", []))
            elif kind == "load":
                t, dev = arg
                self._load(t, dev)
        except Exception as e:
            self.log["failed"].append("%s: %s" % (kind, e))
            self.s.log_message("RefDeck builder: %s failed: %s" % (kind, e))

    def _queue_devices(self, t, devs):
        # loads go to the front of the queue so a track's chain is finished before the next track starts
        self.queue[0:0] = [("load", (t, d)) for d in devs]

    def _load(self, t, dev):
        name = dev.get("device") or dev.get("plugin")
        item = self._find(name, plugin="plugin" in dev)
        if item is None:
            self.log["failed"].append("not in the browser: " + name)
            return
        song = self.s.song()
        song.view.selected_track = t
        if len(t.devices) > 0:
            song.view.select_device(t.devices[-1])
        before = len(t.devices)   # load_item may add the device straight away or on a later tick
        Live.Application.get_application().browser.load_item(item)
        self.wait = (t, before, 0, dev)

    def _check_wait(self):
        t, before, ticks, dev = self.wait
        name = dev.get("device") or dev.get("plugin")
        if len(t.devices) > before:
            self.wait = None
            d = t.devices[-1]
            self.log["loaded"].append("%s: %s" % (t.name, name))
            if name not in self.log["params"]:
                self.log["params"][name] = [p.name for p in d.parameters]
            for pname, val in (dev.get("params") or {}).items():
                self._set(t, d, pname, val)
            if dev.get("off"):
                self._set(t, d, "Device On", False)
            return
        if ticks > 40:   # about 4 s
            self.wait = None
            self.log["failed"].append("%s: %s did not load" % (t.name, name))
            return
        self.wait = (t, before, ticks + 1, dev)

    # ------------------------------------------------------------------ browser
    def _find(self, name, plugin):
        key = (name, plugin)
        if key in self._items:
            return self._items[key]
        browser = Live.Application.get_application().browser
        roots = [browser.plugins] if plugin else [browser.audio_effects]
        found = []

        def walk(item, depth, path):
            if depth > 6 or len(found) > 4:
                return
            for c in item.children:
                if c.name == name and c.is_loadable:
                    found.append((path, c))
                    continue
                if c.is_folder or (len(c.children) > 0 and depth < 3):
                    walk(c, depth + 1, path + [c.name])

        for r in roots:
            walk(r, 0, [])
        best = None
        for path, c in found:
            if plugin and "VST3" in path:
                best = c
                break
        if best is None and found:
            best = found[0][1]
        self._items[key] = best
        return best

    # ------------------------------------------------------------------ parameters
    def _param(self, d, pname):
        low = pname.lower()
        for p in d.parameters:
            if p.name.lower() == low:
                return p
        for p in d.parameters:
            if p.name.lower().startswith(low):
                return p
        return None

    def _set(self, t, d, pname, val):
        p = self._param(d, pname)
        if p is None:
            self.log["paramErrors"].append("%s / %s: no parameter '%s'" % (t.name, d.name, pname))
            return
        try:
            if isinstance(val, bool):
                p.value = p.max if val else p.min
            elif isinstance(val, str):
                items = list(p.value_items) if p.is_quantized else []
                idx = None
                for i, it in enumerate(items):
                    if it.lower() == val.lower():
                        idx = i
                        break
                if idx is None:
                    for i, it in enumerate(items):
                        if val.lower() in it.lower():
                            idx = i
                            break
                if idx is None:
                    self.log["paramErrors"].append("%s / %s: '%s' has no choice '%s' (%s)" % (t.name, d.name, p.name, val, ", ".join(items)))
                    return
                p.value = p.min + idx
            else:
                self._set_display(p, float(val))
        except Exception as e:
            self.log["paramErrors"].append("%s / %s / %s: %s" % (t.name, d.name, pname, e))

    def _set_display(self, p, target):
        if p.is_quantized:
            best, bestd = p.value, 1e18
            v = p.min
            while v <= p.max + 1e-9:
                n = _num(p.str_for_value(v))
                if n is not None and abs(n - target) < bestd:
                    best, bestd = v, abs(n - target)
                v += 1.0
            p.value = best
            return
        lo, hi = p.min, p.max
        nlo, nhi = _num(p.str_for_value(lo)), _num(p.str_for_value(hi))
        if nlo is None or nhi is None:
            raise ValueError("can't read '%s' values" % p.name)
        increasing = nhi >= nlo
        for _ in range(60):
            mid = (lo + hi) / 2.0
            n = _num(p.str_for_value(mid))
            if n is None:
                break
            if (n < target) == increasing:
                lo = mid
            else:
                hi = mid
        p.value = (lo + hi) / 2.0

    # ------------------------------------------------------------------ done
    def _finish(self):
        self.active = False
        n_ok, n_bad, n_perr = len(self.log["loaded"]), len(self.log["failed"]), len(self.log["paramErrors"])
        self.message = "Build done: %d devices loaded, %d problems, %d parameter warnings (see template-build-log.json)." % (n_ok, n_bad, n_perr)
        self.log["finished"] = int(time.time())
        try:
            with open(self.log_path, "w") as f:
                json.dump(self.log, f, indent=1)
            with open(self.log_path.replace(".json", "-status.txt"), "w") as f:
                f.write(self.message + "\n")
        except Exception as e:
            self.s.log_message("RefDeck builder: couldn't write the log: %s" % e)
