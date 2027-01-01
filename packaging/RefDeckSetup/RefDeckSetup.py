import json
import os
import re
import time

import Live
from _Framework.ControlSurface import ControlSurface

from .TemplateBuilder import TemplateBuilder

SUPPORT_DIR = os.path.expanduser("~/Library/Application Support/RefDeck")
COMMAND_FILE = os.path.join(SUPPORT_DIR, "setup-command.json")
STATUS_FILE = os.path.join(SUPPORT_DIR, "setup-status.json")
# template builds can also be started from a file next to this script (for tools that can reach the script folder but not Application Support)
HERE = os.path.dirname(os.path.abspath(__file__))
BUILD_COMMAND = os.path.join(HERE, "build-command.json")
BUILD_LOG = os.path.join(HERE, "template-build-log.json")
SEND_NAME = "RefDeck Send"


def _db(text):
    """'-3.9 dB' -> -3.9, '-inf dB' -> None"""
    if text is None:
        return None
    if "inf" in text:
        return None
    m = re.search(r"-?\d+(\.\d+)?", text)
    return float(m.group(0)) if m else None


class RefDeckSetup(ControlSurface):
    def __init__(self, c_instance):
        ControlSurface.__init__(self, c_instance)
        self._tick = 0
        self._queue = []          # (action, track) still to do, one per display tick so Live stays responsive
        self._last_seq = self._read_last_seq()
        self._message = "Ready."
        self._result = {"added": 0, "removed": 0, "moved": 0, "skipped": 0, "errors": 0}
        self._restore_track = None
        self._send_item = None
        self._builder = TemplateBuilder(self, BUILD_LOG)
        self.log_message("RefDeck Setup loaded")
        self._write_status()

    # Live calls this roughly every 100 ms
    def update_display(self):
        ControlSurface.update_display(self)
        self._tick += 1
        try:
            if self._builder.active:
                self._builder.step()
                if not self._builder.active:
                    self._message = self._builder.message
                    self._write_status()
                return
            if self._queue:
                self._step()
                return
            if self._tick % 3 == 0:
                self._poll_command()
            if self._tick % 10 == 0:
                self._write_status()
        except Exception as e:  # never let an error stop the script
            self.log_message("RefDeck Setup error: %s" % e)

    def disconnect(self):
        ControlSurface.disconnect(self)

    # ---------------------------------------------------------------- commands from RefDeck
    def _read_last_seq(self):
        try:
            with open(STATUS_FILE) as f:
                return int(json.load(f).get("lastSeq", 0))
        except Exception:
            return 0

    def _poll_build_file(self):
        if not os.path.exists(BUILD_COMMAND):
            return
        try:
            with open(BUILD_COMMAND) as f:
                cmd = json.load(f)
            os.remove(BUILD_COMMAND)   # one build per file
        except Exception:
            return
        if cmd.get("action") == "build":
            self._builder.start(cmd)
            self._message = self._builder.message
            self._write_status()

    def _poll_command(self):
        self._poll_build_file()
        if not os.path.exists(COMMAND_FILE):
            return
        try:
            with open(COMMAND_FILE) as f:
                cmd = json.load(f)
        except Exception:
            return
        seq = int(cmd.get("seq", 0))
        if seq <= self._last_seq:
            return
        self._last_seq = seq
        action = cmd.get("action", "")
        if action == "build":
            self._builder.start(cmd)
            self._message = self._builder.message
            self._write_status()
            return
        skip_muted = bool(cmd.get("skipMuted", True))
        skip_empty = bool(cmd.get("skipEmpty", True))
        self._include_groups = bool(cmd.get("includeGroups", False))
        self._result = {"added": 0, "removed": 0, "skipped": 0, "errors": 0}
        self._restore_track = self.song().view.selected_track
        if action == "add":
            if self._find_send_item() is None:
                self._message = "Couldn't find RefDeck Send in Live's plug-in browser. Rescan plug-ins (Settings > Plug-Ins) and try again."
                self._write_status()
                return
            for t in self.song().tracks:
                if self._has_send(t):
                    # already has one: make sure it is the last device, so it measures what the track really sends
                    if not self._send_is_last(t):
                        self._queue.append(("move", t))
                    else:
                        self._result["skipped"] += 1
                    continue
                reason = self._skip_reason(t, skip_muted, skip_empty)
                if reason is None:
                    self._queue.append(("add", t))
                else:
                    self._result["skipped"] += 1
            self._message = "Adding or moving RefDeck Send on %d tracks..." % len(self._queue)
        elif action == "remove":
            for t in list(self.song().tracks) + list(self.song().return_tracks):
                if self._has_send(t):
                    self._queue.append(("remove", t))
            self._message = "Removing RefDeck Send from %d tracks..." % len(self._queue)
        if not self._queue:
            self._finish()
        self._write_status()

    def _skip_reason(self, t, skip_muted, skip_empty):
        if getattr(t, "is_foldable", False) and not getattr(self, "_include_groups", False):
            return "group"                       # groups carry their tracks' sum (RefDeck's Lanes page can use them; Phasing leaves them out)
        if not getattr(t, "has_audio_output", True):
            return "no audio"
        if getattr(t, "is_frozen", False):
            return "frozen"
        if skip_muted and t.mute:
            return "muted"
        if skip_empty and not getattr(t, "is_foldable", False) and not self._has_clips(t):
            return "empty"                       # groups hold no clips of their own: if you asked for groups, you get them
        return None

    def _children(self, g):
        # tracks inside group g, at any depth
        out = []
        for t in self.song().tracks:
            p = t.group_track if getattr(t, "is_grouped", False) else None
            while p is not None:
                if p == g:
                    out.append(t)
                    break
                p = p.group_track if getattr(p, "is_grouped", False) else None
        return out

    def _has_clips(self, t):
        if getattr(t, "is_foldable", False):
            # a group holds no clips of its own: it is "empty" only if every track inside it is
            return any(self._has_clips(c) for c in self._children(t) if not getattr(c, "is_foldable", False))
        try:
            if len(t.arrangement_clips) > 0:
                return True
        except Exception:
            pass
        try:
            return any(s.has_clip for s in t.clip_slots)
        except Exception:
            return True

    def _has_send(self, t):
        return any(d.name.startswith(SEND_NAME) for d in t.devices)

    def _send_is_last(self, t):
        devs = list(t.devices)
        return len(devs) > 0 and devs[-1].name.startswith(SEND_NAME)

    def _move_send_to_end(self, t):
        devs = list(t.devices)
        idx = [i for i, d in enumerate(devs) if d.name.startswith(SEND_NAME)]
        if not idx or idx[-1] == len(devs) - 1:
            return False
        last = idx[-1]                 # the last send on the track (an earlier one may be a deliberate [pre] send)
        song = self.song()
        if hasattr(song, "move_device"):
            try:
                song.move_device(devs[last], t, len(devs))
            except Exception:
                song.move_device(devs[last], t, len(devs) - 1)
        else:
            # older Live: take it out and load a fresh one after the last device
            t.delete_device(last)
            song.view.selected_track = t
            if len(t.devices) > 0:
                song.view.select_device(t.devices[-1])
            Live.Application.get_application().browser.load_item(self._find_send_item())
        return self._send_is_last(t)

    # ---------------------------------------------------------------- doing the work, one track per tick
    def _step(self):
        action, t = self._queue.pop(0)
        try:
            if action == "add":
                if not self._has_send(t):
                    self.song().view.selected_track = t
                    if len(t.devices) > 0:
                        self.song().view.select_device(t.devices[-1])   # load after the last device
                    Live.Application.get_application().browser.load_item(self._find_send_item())
                    self._result["added"] += 1
            elif action == "move":
                if self._move_send_to_end(t):
                    self._result["moved"] += 1
                else:
                    self._result["errors"] += 1
                    self.log_message("RefDeck Setup: couldn't move RefDeck Send to the end of %s" % t.name)
            elif action == "remove":
                for i in reversed(range(len(t.devices))):
                    if t.devices[i].name.startswith(SEND_NAME):
                        t.delete_device(i)
                        self._result["removed"] += 1
        except Exception as e:
            self._result["errors"] += 1
            self.log_message("RefDeck Setup: %s on %s failed: %s" % (action, t.name, e))
        if not self._queue:
            self._finish()

    def _finish(self):
        r = self._result
        parts = []
        if r["added"]:
            parts.append("added %d" % r["added"])
        if r["removed"]:
            parts.append("removed %d" % r["removed"])
        if r.get("moved"):
            parts.append("moved %d to the end of the chain" % r["moved"])
        if r["skipped"]:
            parts.append("skipped %d (groups, muted, empty or already done)" % r["skipped"])
        if r["errors"]:
            parts.append("%d failed - see Live's Log.txt" % r["errors"])
        self._message = ("Done: " + ", ".join(parts) + ".") if parts else "Nothing to do."
        try:
            if self._restore_track is not None:
                self.song().view.selected_track = self._restore_track
        except Exception:
            pass
        self._restore_track = None
        self._write_status()

    def _find_send_item(self):
        if self._send_item is not None:
            return self._send_item
        browser = Live.Application.get_application().browser
        found = []

        def walk(item, depth):
            if depth > 5 or found:
                return
            for c in item.children:
                if c.is_loadable and c.name.startswith(SEND_NAME):
                    found.append(c)
                    return
                if c.is_folder or len(c.children) > 0:
                    walk(c, depth + 1)

        walk(browser.plugins, 0)          # VST3 first if both formats are installed
        self._send_item = found[0] if found else None
        return self._send_item

    # ---------------------------------------------------------------- status for RefDeck
    def _write_status(self):
        tracks = []
        try:
            for t in self.song().tracks:
                vol = t.mixer_device.volume
                db = _db(vol.str_for_value(vol.value))
                entry = {"name": t.name, "muted": bool(t.mute) or db is None, "hasSend": self._has_send(t),
                         "isGroup": bool(getattr(t, "is_foldable", False))}
                try:
                    if getattr(t, "is_grouped", False) and t.group_track is not None:
                        entry["group"] = t.group_track.name
                except Exception:
                    pass
                if db is not None:
                    entry["volumeDb"] = db
                tracks.append(entry)
        except Exception as e:
            self.log_message("RefDeck Setup status: %s" % e)
        status = {"alive": int(time.time()), "lastSeq": self._last_seq, "message": self._message,
                  "busy": len(self._queue) > 0 or self._builder.active, "tracks": tracks}
        try:
            if not os.path.isdir(SUPPORT_DIR):
                os.makedirs(SUPPORT_DIR)
            tmp = STATUS_FILE + ".tmp"
            with open(tmp, "w") as f:
                json.dump(status, f)
            os.replace(tmp, STATUS_FILE)
        except Exception as e:
            self.log_message("RefDeck Setup couldn't write status: %s" % e)
