"""Interpret the firmware's compact health summary and show a live hover table."""
import re
import tkinter as tk

FIELDS = ('H', 'A', 'n', 'aq', 'ar', 'ad', 'ae', 'hs', 'hn', 'hq', 'hg')
STATE_MEANINGS = {
    'H': {
        'LEARN': 'High-tier detector is gathering history.',
        'LEARNING': 'High-tier detector is gathering history.',
        'NORMAL': 'High-tier detector reports normal monitoring.',
        'SUSPECT': 'High-tier pattern is suspicious; reset conditions are not yet confirmed.',
        'CONFIRMED': 'High-tier pattern meets detector criteria; reset still depends on safeguards.',
    },
    'A': {
        'LEARN': 'Lower-tier advisory is gathering history.',
        'LEARNING': 'Lower-tier advisory is gathering history.',
        'IDLE': 'Lower-tier advisory is not currently tracking a candidate.',
        'WATCH': 'Lower-tier advisory is tracking an elevated reading.',
        'SUSPECT': 'Lower-tier advisory detected a sustained quiet pattern; it does not trigger a reset.',
    },
}


def health_rows(message):
    """Return field, transmitted value and explanation; never infer missing values."""
    if not isinstance(message, str):
        return []
    summaries = re.findall(r'\{([^{}]*)\}', message)
    values = {}
    for summary in summaries:
        pairs = dict(re.findall(r'\b(H|A|n|aq|ar|ad|ae|hs|hn|hq|hg):([^\s{}]+)', summary))
        if 'H' in pairs or 'A' in pairs:
            values = pairs
    if not values:
        return []
    rows = []
    for field in FIELDS:
        value = values.get(field)
        if value is None:
            rows.append((field, '—', 'Not included in this device message.'))
            continue
        if field in STATE_MEANINGS:
            meaning = STATE_MEANINGS[field].get(value.upper(), 'Unrecognized state reported by the device.')
        elif field == 'n':
            meaning = 'Retained valid one-minute samples (maximum 180).'
        elif field == 'aq':
            meaning = 'Lower-tier quiet-period duration, in minutes.'
        elif field == 'ar':
            meaning = 'Lower-tier 30-minute CO₂ range, in ppm; zero can also mean inactive or unavailable.'
        elif field == 'ad':
            meaning = 'Lower-tier change between recent and earlier five-minute means, in ppm; zero may mean inactive.'
        elif field == 'ae':
            meaning = {'1': 'Supporting temperature or absolute-humidity change detected.',
                       '0': 'No supporting change indicated; environmental data may be unavailable.'}.get(value, 'Environmental support flag reported by the device.')
        elif field == 'hs':
            meaning = 'High-tier candidate step size, in ppm; zero means no candidate is reported.'
        elif field == 'hn':
            meaning = 'Estimated short-term CO₂ variation, in ppm.'
        elif field == 'hq':
            meaning = 'High-tier quiet-period duration, in minutes.'
        else:
            meaning = {'1': 'Clock, RTC and cooldown guard permit a reset if all other conditions are met; no reset is implied.',
                       '0': 'Clock, RTC or cooldown guard currently prevents an automatic reset.'}.get(value, 'Reset guard flag reported by the device.')
        rows.append((field, value, meaning))
    return rows


class HealthTooltip:
    """Non-interactive table, created only while the pointer is over the Info label."""
    def __init__(self, widget):
        self.widget = widget
        self.window = None
        self.pending = None
        self.last_message = None
        widget.bind('<Enter>', self._enter, add='+')
        widget.bind('<Leave>', self._leave, add='+')
        widget.bind('<Destroy>', self._leave, add='+')

    def _enter(self, _event=None):
        self._cancel()
        self.pending = self.widget.after(300, self._show)

    def _cancel(self):
        if self.pending is not None:
            try:
                self.widget.after_cancel(self.pending)
            except tk.TclError:
                pass
            self.pending = None

    def _leave(self, _event=None):
        self._cancel()
        if self.window is not None:
            self.window.destroy()
            self.window = None
        self.last_message = None

    def _show(self):
        self.pending = None
        self.window = tk.Toplevel(self.widget)
        self.window.withdraw()
        self.window.overrideredirect(True)
        self.window.configure(bg='#334155', padx=1, pady=1)
        self.window.attributes('-topmost', True)
        self.update(self.widget.cget('text'))
        self.window.update_idletasks()
        x = self.widget.winfo_rootx()
        y = self.widget.winfo_rooty() + self.widget.winfo_height() + 5
        width, height = self.window.winfo_reqwidth(), self.window.winfo_reqheight()
        x = max(0, min(x, self.widget.winfo_screenwidth() - width))
        if y + height > self.widget.winfo_screenheight():
            y = max(0, self.widget.winfo_rooty() - height - 5)
        self.window.geometry(f'+{x}+{y}')
        self.window.deiconify()

    def update(self, message):
        if self.window is None or message == self.last_message:
            return
        self.last_message = message
        for child in self.window.winfo_children():
            child.destroy()
        body = tk.Frame(self.window, bg='#101826', padx=9, pady=7)
        body.pack()
        rows = health_rows(message)
        if not rows:
            tk.Label(body, text='Health details are not included in the current Info message.',
                     fg='#cbd5e1', bg='#101826', font=('Segoe UI', 10)).grid(row=0, column=0, sticky='w')
            return
        for col, title in enumerate(('Field', 'Your value', 'Meaning')):
            tk.Label(body, text=title, fg='#f1f5f9', bg='#101826', font=('Segoe UI', 10, 'bold'),
                     anchor='w').grid(row=0, column=col, sticky='w', padx=(4, 14), pady=(0, 5))
        wrap = max(280, min(600, self.widget.winfo_screenwidth() - 230))
        for row, values in enumerate(rows, 1):
            for col, text in enumerate(values):
                tk.Label(body, text=text, fg='#dbe4f0', bg='#101826', font=('Segoe UI', 10),
                         anchor='w', justify='left', wraplength=wrap if col == 2 else 0).grid(
                             row=row, column=col, sticky='nw', padx=(4, 14), pady=2)
