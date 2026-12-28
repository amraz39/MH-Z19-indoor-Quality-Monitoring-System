"""Parse and store device restart events without inventing timestamps."""
import csv
import os
import re
from datetime import datetime, timedelta

_HEADER = re.compile(r'^RJ1,([0-9a-fA-F]{8}),(\d{1,5}),([NPFR])$')
_EVENT = re.compile(r'^([0-9a-fA-F]{8}),(\d{1,3}),(\d{1,10})$')
LABELS = {
    0: ('ESP8266 boot', 'Power-on or normal startup'),
    1: ('ESP8266 restart', 'Hardware watchdog reset'),
    2: ('ESP8266 restart', 'Processor exception'),
    3: ('ESP8266 restart', 'Software watchdog reset'),
    4: ('ESP8266 restart', 'Software restart; source not identified'),
    5: ('ESP8266 boot', 'Wake from deep sleep'),
    6: ('ESP8266 restart', 'External reset signal'),
    20: ('ESP8266 recovery', 'Restart requested; confirmation pending'),
    21: ('ESP8266 recovery', 'Requested recovery restart confirmed'),
    22: ('Restart inhibited', 'Recovery restart blocked because RTC storage failed'),
    30: ('CO2 sensor reset', 'Manual reset command sent'),
    31: ('CO2 sensor reset', 'Automatic reset command sent'),
    255: ('ESP8266 restart', 'Reset reason unavailable'),
    100: ('ESP8266 recovery', 'Restart was requested; next boot reported power-on. Cause is uncertain.'),
    101: ('ESP8266 recovery', 'Restart was requested; next boot reported a hardware watchdog reset.'),
    102: ('ESP8266 recovery', 'Restart was requested; next boot reported a processor exception.'),
    103: ('ESP8266 recovery', 'Restart was requested; next boot reported a software watchdog reset.'),
    105: ('ESP8266 recovery', 'Restart was requested; next boot reported wake from deep sleep.'),
    106: ('ESP8266 recovery', 'Restart was requested; next boot reported an external reset.'),
    199: ('ESP8266 recovery', 'Restart was requested; next boot reason is unavailable.'),
    250: ('ESP8266 boot observed', 'Initialization first seen in the local log; exact reason and time are unknown.'),
}


def event_description(event):
    title, detail = LABELS.get(event['code'], ('Restart event', 'Reason unavailable'))
    return title, detail


def event_explanation(event):
    """Explain what the reset code establishes, without inventing a cause."""
    code = event.get('code')
    if code == 1:
        return ('Hardware watchdog expired; the ESP8266 restarted.\n'
                'Exact stalled operation and underlying cause are unknown.\n'
                'This is not a CO2 health-detector reset command.')
    if code == 3:
        return ('ESP8266 software watchdog expired; exact stalled operation unknown.\n'
                'This is not a CO2 health-detector reset command.')
    if code == 21:
        return 'Firmware requested an ESP8266 restart after no accepted readings for five minutes.'
    if code == 20:
        return 'Firmware requested a restart after no accepted readings for five minutes; confirmation pending.'
    if code == 30:
        return 'Manual CO2 sensor reset command sent; sensor acceptance is not confirmed.'
    if code == 31:
        return 'Automatic CO2 sensor reset command sent after health checks; sensor acceptance is not confirmed.'
    if code == 101:
        return 'Recovery was requested, but boot reported hardware watchdog; exact cause unknown.'
    return ''


WATCHDOG_STAGES = {1:'Between traced operations', 2:'WiFi/Blynk connection', 3:'NTP update',
                   4:'Temperature/humidity read', 5:'CO2 PWM read', 6:'CO2 UART read',
                   7:'CO2 health check and checkpoint', 8:'Blynk data publication', 9:'Startup'}


def parse_watchdog_trace(value, journal):
    """Accept only a trace paired with this fresh journal's watchdog boot."""
    if not isinstance(value, str) or not journal:
        return None
    match = re.fullmatch(r'WD1,([0-9a-fA-F]{8}),([0-9]{1,2})', value)
    if not match:
        return None
    event_id, stage = match.group(1).lower(), int(match.group(2))
    if event_id != journal['boot_id'] or stage not in WATCHDOG_STAGES:
        return None
    if not any(e['id'] == event_id and e['code'] in (1, 3, 101, 103) for e in journal['events']):
        return None
    return event_id, stage


class WatchdogTraceStore:
    def __init__(self, path):
        self.path, self.stages = path, {}
        if os.path.exists(path):
            with open(path, newline='', encoding='utf-8') as f:
                for row in csv.DictReader(f):
                    try:
                        if re.fullmatch(r'[0-9a-f]{8}', row['id']) and int(row['stage']) in WATCHDOG_STAGES:
                            self.stages[row['id']] = int(row['stage'])
                    except (KeyError, ValueError, TypeError):
                        pass
    def ingest(self, trace):
        if trace is None or self.stages.get(trace[0]) == trace[1]:
            return False
        event_id, stage = trace
        header = not os.path.exists(self.path) or os.path.getsize(self.path) == 0
        with open(self.path, 'a', newline='', encoding='utf-8') as f:
            writer=csv.writer(f)
            if header: writer.writerow(('id','stage'))
            writer.writerow((event_id,stage))
        self.stages[event_id] = stage
        return True


def previous_observation(frame, when):
    """Last logged pre-event sample within 30 s; it may be cached telemetry."""
    if frame is None or frame.empty or not {'timestamp', 'co2', 'message'}.issubset(frame.columns):
        return None
    eligible = frame[(frame['timestamp'] < when) & (frame['timestamp'] >= when - timedelta(seconds=30))]
    if eligible.empty:
        return None
    row = eligible.sort_values('timestamp').iloc[-1]
    try:
        value = float(row['co2'])
        if not (0 <= value <= 5500):
            return None
    except (ValueError, TypeError):
        return None
    message = str(row['message'])[:180].replace('\n', ' ')
    return f"Last logged before event: {value:.1f} ppm at {row['timestamp']:%H:%M:%S}; {message} (may be cached)"


def nearest_marker(markers, cursor_x, max_distance=7):
    """Return the closest (pixel_x, event) marker within the hover radius."""
    if not markers:
        return None
    best = min(markers, key=lambda item: abs(item[0] - cursor_x))
    return best[1] if abs(best[0] - cursor_x) <= max_distance else None


def plot_restart_markers(ax, events):
    """Draw one line per unique stored event; callers keep events for hover."""
    seen_labels = set()
    for when, event in events:
        is_sensor = event['code'] in (30, 31)
        marker_label = 'CO2 sensor reset' if is_sensor else 'ESP8266 restart'
        label = marker_label if marker_label not in seen_labels else '_nolegend_'
        seen_labels.add(marker_label)
        ax.axvline(when, color='#ffad33' if is_sensor else '#ff5e72',
                   linewidth=1.2, linestyle=':', alpha=0.9, label=label)


def infer_recorded_boots(frame):
    """Infer old boots only from a nearby transition to the startup message."""
    if frame.empty or 'message' not in frame or 'timestamp' not in frame:
        return []
    is_boot = frame['message'].fillna('').astype(str).str.contains(
        'Initializacia senzora', case=False, regex=False)
    gap = frame['timestamp'].diff().dt.total_seconds()
    starts = is_boot & ~is_boot.shift(fill_value=False) & gap.ge(0) & gap.le(30)
    result = []
    for when in frame.loc[starts, 'timestamp']:
        when = when.to_pydatetime() if hasattr(when, 'to_pydatetime') else when
        if result and 0 <= (when - result[-1][0]).total_seconds() <= 120:
            continue  # Retained/stale startup messages may briefly alternate.
        result.append((when, {'id': 'observed-' + when.strftime('%Y%m%d%H%M%S'),
                              'code': 250, 'epoch': 0}))
    return result


def combine_markers(journal_events, observed_events):
    """Prefer a journal boot over an old startup marker for the same reboot."""
    result = list(journal_events)
    for when, event in observed_events:
        duplicate = any(item['code'] not in (22, 30, 31) and
                        abs((jtime - when).total_seconds()) <= 180
                        for jtime, item in journal_events)
        if not duplicate:
            result.append((when, event))
    return sorted(result, key=lambda pair: pair[0])


def parse_journal(value):
    if not isinstance(value, str):
        return None
    parts = value.split('|')
    header = _HEADER.fullmatch(parts[0])
    if not header or len(parts) > 4:
        return None
    result = []
    for raw in parts[1:]:
        match = _EVENT.fullmatch(raw)
        if not match:
            return None
        event_id, code, epoch = match.group(1).lower(), int(match.group(2)), int(match.group(3))
        if event_id == '00000000' or code not in LABELS or (epoch and epoch < 1704067200):
            return None
        result.append({'id': event_id, 'code': code, 'epoch': epoch})
    if len({event['id'] for event in result}) != len(result):
        return None
    return {'boot_id': header.group(1).lower(), 'network_losses': int(header.group(2)),
            'resume': header.group(3), 'events': result}


class RestartStore:
    FIELDS = ('id', 'code', 'epoch', 'seen_at')

    def __init__(self, path):
        self.path = path
        self.events = {}
        if os.path.exists(path):
            with open(path, newline='', encoding='utf-8') as f:
                for row in csv.DictReader(f):
                    try:
                        code, epoch = int(row['code']), int(row['epoch'])
                        if re.fullmatch(r'[0-9a-f]{8}', row['id']) and code in LABELS and epoch >= 0:
                            self.events[row['id']] = {'id': row['id'], 'code': code,
                                                      'epoch': epoch, 'seen_at': row['seen_at']}
                    except (KeyError, ValueError, TypeError):
                        continue

    def ingest(self, events, now=None):
        now = now or datetime.now()
        changed = []
        for event in events:
            old = self.events.get(event['id'])
            if old and old['code'] in (21, 100, 101, 102, 103, 105, 106, 199) and event['code'] == 20:
                continue  # A stale cached request cannot undo confirmation.
            if old and old['epoch'] and not event['epoch']:
                event = dict(event, epoch=old['epoch'])
            if old and old['code'] == event['code'] and old['epoch'] == event['epoch']:
                continue
            # A request and its confirmation carry one ID and one graph marker.
            row = dict(event, seen_at=now.strftime('%Y-%m-%d %H:%M:%S'))
            changed.append(row)
        if changed:
            needs_header = not os.path.exists(self.path) or os.path.getsize(self.path) == 0
            with open(self.path, 'a', newline='', encoding='utf-8') as f:
                writer = csv.DictWriter(f, fieldnames=self.FIELDS)
                if needs_header:
                    writer.writeheader()
                writer.writerows(changed)
            for row in changed:
                self.events[row['id']] = row
        return changed

    def visible(self, start, end):
        found = []
        for item in self.events.values():
            if not item['epoch'] or item['code'] == 22:
                continue
            try:
                when = datetime.fromtimestamp(item['epoch'])
            except (ValueError, OverflowError, OSError):
                continue
            if start <= when <= end:
                found.append((when, item))
        return sorted(found, key=lambda pair: pair[0])

    def prune(self, now=None, days=7):
        cutoff = (now or datetime.now()) - timedelta(days=days)
        keep = {}
        for key, row in self.events.items():
            try:
                if datetime.strptime(row['seen_at'], '%Y-%m-%d %H:%M:%S') >= cutoff:
                    keep[key] = row
            except (ValueError, TypeError):
                keep[key] = row
        temp = self.path + '.tmp'
        try:
            with open(temp, 'w', newline='', encoding='utf-8') as f:
                writer = csv.DictWriter(f, fieldnames=self.FIELDS)
                writer.writeheader()
                writer.writerows(keep.values())
            os.replace(temp, self.path)
            self.events = keep
        finally:
            if os.path.exists(temp):
                os.remove(temp)
