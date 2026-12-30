"""Fetch and merge actual Blynk CO2 samples without inventing missing values."""
import gzip
import io
from datetime import datetime, timedelta
import numpy as np
import pandas as pd
import requests
import matplotlib.dates as mdates
from matplotlib.collections import PolyCollection
from tls_config import safe_redirect
from sensor_status import co2_unavailable

LOCAL_COLOR = '#00bfff'
SERVER_COLOR = '#bd8cff'
MISSING_COLOR = '#f59e0b'
LOCAL_GAP_S = 20
SERVER_GAP_S = 90
SERVER_BUCKET_S = 60
MAX_RESPONSE = 24 * 1024 * 1024
MAX_DECOMPRESSED = 32 * 1024 * 1024


def _get_history_text(session, host, port, token, pin, optional=False):
    url = f'https://{host}:{port}/{token}/data/V{pin}'
    for _ in range(4):
        with session.get(url, timeout=(4, 12), allow_redirects=False, stream=True) as response:
            if response.status_code in (301, 302, 303, 307, 308):
                url = safe_redirect(url, response.headers.get('Location'), host, port)
                continue
            if optional and response.status_code in (400, 404):
                return None
            if response.status_code != 200:
                raise ValueError(f'History V{pin} unavailable (HTTP {response.status_code})')
            body = bytearray()
            for chunk in response.iter_content(chunk_size=65536):
                body.extend(chunk)
                if len(body) > MAX_RESPONSE:
                    raise ValueError(f'History V{pin} is too large')
            if body[:2] == b'\x1f\x8b':
                with gzip.GzipFile(fileobj=io.BytesIO(body)) as stream:
                    data = stream.read(MAX_DECOMPRESSED + 1)
                if len(data) > MAX_DECOMPRESSED:
                    raise ValueError(f'History V{pin} is too large')
            else:
                data = body
            return data.decode('utf-8', errors='replace')
    raise ValueError('Too many history redirects')


class HistoryRefresh:
    """Coalesce range changes while one history request is in flight."""
    def __init__(self):
        self.busy = False
        self.pending = False

    def request(self):
        if self.busy:
            self.pending = True
            return False
        self.busy = True
        return True

    def completed(self):
        self.busy = False
        rerun = self.pending
        self.pending = False
        return rerun


def fetch_history_pin(host, port, token, pin, optional=True):
    """Shared secure history download for automatic fills and manual export."""
    with requests.Session() as session:
        session.trust_env = False
        return _get_history_text(session, host, port, token, pin, optional)


def fetch_server_history(host, port, token, now=None):
    """Use a separate TLS-verified session so history cannot block live polls."""
    with requests.Session() as session:
        session.trust_env = False
        numeric = _get_history_text(session, host, port, token, 12, optional=True)
        try:
            messages = _get_history_text(session, host, port, token, 3, optional=True)
        except (requests.RequestException, ValueError, OSError):
            messages = None
    return parse_server_history(numeric, messages, now), bool(messages and messages.strip())


def parse_server_history(numeric, messages=None, now=None):
    """V12 is a server-recorded minute average; V3 is optional status context."""
    now = now or datetime.now()
    start_epoch = (now - timedelta(days=7, minutes=2)).timestamp() * 1000
    end_epoch = (now + timedelta(minutes=1)).timestamp() * 1000
    values = {}
    for line in (numeric or '').splitlines():
        fields = line.split(',', 2)
        if len(fields) < 2:
            continue
        try:
            value, ts = float(fields[0].strip()), int(fields[1].strip())
            if np.isfinite(value) and 0 <= value <= 5500 and start_epoch <= ts <= end_epoch:
                values[ts] = value
        except (ValueError, OverflowError):
            continue
    if not values:
        return pd.DataFrame(columns=['timestamp', 'co2'])
    stale = []
    for line in (messages or '').splitlines():
        fields = line.rsplit(',', 1)
        if len(fields) != 2 or not (co2_unavailable(fields[0]) or 'Initializacia senzora' in fields[0]):
            continue
        try:
            ts = int(fields[1].strip())
            if start_epoch - 60000 <= ts <= end_epoch + 60000:
                stale.append(ts)
        except ValueError:
            continue
    stale.sort()
    stale_array = np.asarray(stale, dtype=np.int64)
    result = []
    for ts, value in sorted(values.items()):
        # A recorded minute overlapping sensor warm-up/stale status is not
        # trustworthy. V3 absence is not treated as proof of validity.
        if len(stale_array):
            i = np.searchsorted(stale_array, ts - 60000, side='left')
            if i < len(stale_array) and stale_array[i] <= ts + 60000:
                continue
        try:
            result.append((datetime.fromtimestamp(ts / 1000.0), value))
        except (ValueError, OverflowError, OSError):
            pass
    return pd.DataFrame(result, columns=['timestamp', 'co2'])


def _within_seconds(queries, references, seconds):
    if len(queries) == 0:
        return np.zeros(0, dtype=bool)
    if len(references) == 0:
        return np.zeros(len(queries), dtype=bool)
    q = np.asarray(queries, dtype='datetime64[ns]').astype('int64')
    r = np.sort(np.asarray(references, dtype='datetime64[ns]').astype('int64'))
    pos = np.searchsorted(r, q)
    before = np.maximum(pos - 1, 0)
    after = np.minimum(pos, len(r) - 1)
    return np.minimum(np.abs(q-r[before]), np.abs(q-r[after])) <= seconds * 1_000_000_000


def _bucket_has_local(queries, references):
    """Does the server minute [timestamp, timestamp + 60s) contain a local sample?"""
    if len(queries) == 0 or len(references) == 0:
        return np.zeros(len(queries), dtype=bool)
    q = np.asarray(queries, dtype='datetime64[ns]').astype('int64')
    r = np.sort(np.asarray(references, dtype='datetime64[ns]').astype('int64'))
    pos = np.searchsorted(r, q, side='left')
    return (pos < len(r)) & (r[np.minimum(pos, len(r)-1)] < q + SERVER_BUCKET_S * 1_000_000_000)


def merge_history(local, server, start, end):
    """Keep every local valid sample; insert server points only in local gaps."""
    columns = ['timestamp', 'temperature', 'humidity', 'co2', 'message', 'source']
    local = local.copy()
    for name in ('timestamp', 'temperature', 'humidity', 'co2', 'message'):
        if name not in local:
            local[name] = pd.Series(dtype='object')
    local['timestamp'] = pd.to_datetime(local['timestamp'], errors='coerce')
    local['co2'] = pd.to_numeric(local['co2'], errors='coerce')
    local = local.dropna(subset=['timestamp']).sort_values('timestamp')
    local = local[(local.timestamp >= start-timedelta(seconds=SERVER_GAP_S)) &
                  (local.timestamp <= end+timedelta(seconds=SERVER_GAP_S))]
    local['source'] = 'real-time'
    valid = local[local.co2.notna() & np.isfinite(local.co2)].copy()
    # Explicit sensor-invalid entries interrupt the graph even if cached
    # server data exist. Generic offline blanks can be filled from the server.
    blocked = local[local.co2.isna() & local.message.map(co2_unavailable)].copy()
    blocked['source'] = 'missing'
    server = server.copy() if server is not None else pd.DataFrame()
    if not server.empty:
        server['timestamp'] = pd.to_datetime(server['timestamp'], errors='coerce')
        server['co2'] = pd.to_numeric(server['co2'], errors='coerce')
        server = server.dropna(subset=['timestamp', 'co2']).sort_values('timestamp')
        server = server[np.isfinite(server.co2)]
        server = server[(server.timestamp >= start) & (server.timestamp <= end)]
        if not server.empty:
            keep = ~_bucket_has_local(server.timestamp, valid.timestamp)
            if not blocked.empty:
                keep &= ~_within_seconds(server.timestamp, blocked.timestamp, 60)
            server = server.loc[keep].copy()
            server['temperature'] = np.nan
            server['humidity'] = np.nan
            server['message'] = ''
            server['source'] = 'server'
    else:
        server = pd.DataFrame(columns=columns)
    combined = pd.concat([valid[columns], blocked[columns], server.reindex(columns=columns)], ignore_index=True)
    combined['timestamp'] = pd.to_datetime(combined['timestamp'], errors='coerce')
    combined['co2'] = pd.to_numeric(combined['co2'], errors='coerce')
    combined = combined[(combined.timestamp >= start) & (combined.timestamp <= end)]
    return combined.sort_values(['timestamp', 'source'], kind='stable').reset_index(drop=True)


def _geometry(frame, start, end):
    start_num, end_num = mdates.date2num(start), mdates.date2num(end)
    if frame.empty:
        return np.array([]), np.array([]), np.array([], dtype=object), np.array([], dtype=int), np.array([], dtype=bool), [(start_num, end_num)]
    x = mdates.date2num(frame.timestamp.dt.to_pydatetime())
    y = pd.to_numeric(frame.co2, errors='coerce').to_numpy(dtype=float)
    source = frame.source.to_numpy()
    positions = np.flatnonzero(np.isfinite(y))
    if len(positions) == 0:
        return x, y, source, positions, np.array([], dtype=bool), [(start_num, end_num)]
    left, right = positions[:-1], positions[1:]
    seconds = (x[right]-x[left])*86400
    both_local = (source[left] == 'real-time') & (source[right] == 'real-time')
    limit = np.where(both_local, LOCAL_GAP_S, SERVER_GAP_S)
    breaks = (right-left > 1) | (seconds > limit + 0.01) | (seconds < 0)
    missing = list(zip(x[left[breaks]], x[right[breaks]]))
    if (x[positions[0]]-start_num)*86400 > SERVER_GAP_S:
        missing.insert(0,(start_num,x[positions[0]]))
    if (end_num-x[positions[-1]])*86400 > SERVER_GAP_S:
        missing.append((x[positions[-1]],end_num))
    return x, y, source, positions, breaks, missing


def history_segments(frame, start, end):
    """Return recorded-point segments and missing intervals in date numbers."""
    x,y,source,positions,breaks,missing = _geometry(frame,start,end)
    if len(positions) < 2:
        return [], [], missing
    left,right=positions[:-1],positions[1:]
    both_local=(source[left]=='real-time') & (source[right]=='real-time')
    segments=np.stack((np.column_stack((x[left],y[left])),
                       np.column_stack((x[right],y[right]))),axis=1)
    return segments[(~breaks)&both_local],segments[(~breaks)&(~both_local)],missing


def plot_history(ax, frame, start, end):
    """Plot measured sources separately and mark missing time as a band."""
    x,y,source,positions,breaks,missing = _geometry(frame,start,end)
    # Use two continuous paths rather than one artist per five-second reading.
    # Explicit NaNs separate large gaps and the other source's data.
    for kind,color,label,limit in (('real-time',LOCAL_COLOR,'CO2 real-time [ppm]',LOCAL_GAP_S),
                                    ('server',SERVER_COLOR,'CO2 server saved [ppm]',SERVER_GAP_S)):
        ys=np.where(source==kind,y,np.nan)
        seconds=np.diff(x)*86400
        inserts=np.flatnonzero((source[:-1]==kind)&(source[1:]==kind)&(seconds>limit+0.01))+1
        xx=np.insert(x,inserts,np.nan) if len(inserts) else x
        yy=np.insert(ys,inserts,np.nan) if len(inserts) else ys
        ax.plot(xx,yy,linestyle='-',linewidth=1.0,marker='o',
                markersize=1.2 if kind=='real-time' else 2.5,color=color,label=label,zorder=3)
    if missing:
        vertices=[[(a,0),(a,1),(b,1),(b,0)] for a,b in missing if b>a]
        if vertices:
            ax.add_collection(PolyCollection(vertices, facecolors=MISSING_COLOR, alpha=0.11,
                                              edgecolors='none', transform=ax.get_xaxis_transform(), zorder=0))
            ax.plot([], [], color=MISSING_COLOR, alpha=0.45, linewidth=8, label='CO2 missing')
    ax.set_xlim(start,end)
    ax.autoscale_view(scalex=False,scaley=True)
