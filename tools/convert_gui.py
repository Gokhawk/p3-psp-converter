#!/usr/bin/env python3
"""convert_gui.py: a window for convert.py and build_eboot.py. It only starts these scripts and shows what it says; everything works without it.

  python3 tools/convert_gui.py"""
import json, os, queue, re, shutil, signal, subprocess, sys, threading, time
import tkinter as tk
from pathlib import Path
from tkinter import filedialog, font as tkfont, messagebox, ttk

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import convert  # noqa: E402
from hostos import PYTHON, WINDOWS  # noqa: E402

SETTINGS = Path(os.environ.get('APPDATA' if WINDOWS else 'XDG_CONFIG_HOME') or Path.home() / '.config') / 'p3-psp-convert.json'
WHAT = {'program': 'the program (EBOOT.PBP)', 'data': 'program data', 'disc': 'game files of the disc'}
WHAT.update({k: s['what'] for k, s in json.loads(convert.VERSIONS.read_text())['steps'].items()})
BACKGROUNDS = json.loads((HERE / 'menu_backgrounds.json').read_text(encoding='utf-8'))
MUSIC = convert.songs()
FIELDS = (('iso', 'Disc image (.iso)', 'file'), ('out', 'Game folder to make', 'folder'),
          ('work', 'Temporary files (may stay empty)', 'folder'), ('program', 'Program (may stay empty)', 'folder'))


def program_folder(v):
    """where the program is built and taken from"""
    return Path(v['program'] or convert.ROOT.parent / 'program')


def models_possible():
    return WINDOWS or bool(shutil.which('PPSSPPHeadless'))  # Windows: convert.py downloads the normal PPSSPP


def second(text):
    """the start of the music as a number: "42", "42.5" or "1:12"; None when it is none"""
    m = re.fullmatch(r'(?:(\d{1,3}):)?(\d{1,4}(?:[.,]\d*)?)', text.strip() or '0')
    return int(m[1] or 0) * 60 + float(m[2].replace(',', '.')) if m else None


def music_options(v):
    return ['--music', v['music'], '--music-start', f'{second(v["music_start"]) or 0:g}'] if v['music'] else []


class Player:
    """plays a WAV file with what the computer has"""
    job = None

    def stop(self):
        if WINDOWS:
            import winsound
            winsound.PlaySound(None, 0)
        elif self.job and self.job.poll() is None:
            self.job.terminate()
            self.job.wait()

    def play(self, path):
        self.stop()
        if WINDOWS:
            import winsound
            try:
                winsound.PlaySound(str(path), winsound.SND_FILENAME | winsound.SND_ASYNC | winsound.SND_NODEFAULT)
            except RuntimeError:
                return False
            return True
        for c in (['pw-play'], ['paplay'], ['aplay', '-q'], ['ffplay', '-nodisp', '-autoexit', '-loglevel', 'quiet']):
            if shutil.which(c[0]):
                self.job = subprocess.Popen([*c, str(path)], stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
                return True
        return False


def command(v, steps, force=False, status=False):
    """the call of convert.py for the values of the window"""
    c = [*PYTHON, '-u', str(HERE / 'convert.py'), '--out', v['out']]
    for k in ('iso', 'work', 'background'):
        if v[k]:
            c += ['--' + k, v[k]]
    p = program_folder(v)
    for k, d in (('--program', p), ('--test-program', p / 'test_program')):
        if (d / 'EBOOT.PBP').exists():
            c += [k, str(d)]
    if v['pc']:
        c.append('--pc')
    c += music_options(v)
    c += ['--save-screen', 'psp' if v['psp_saves'] else 'game']
    c += ['--screen', v['screen'] if v['screen'] in SCREENS else 'wide']
    return c + (['--status'] if status else ['--only', ','.join(steps)] + (['--force'] if force else []))


SCREENS = {'wide': 'wide', '4x3': '4:3 with black bars', 'stretch': '4:3 stretched'}


# --- look: night blue, moon and cyan, all drawn here; pictures of the game only come from the user's disc
NIGHT, DEEP, PANEL, LINE = '#071433', '#0b1d47', '#102a63', '#2a55a8'
TEXT, SOFT, CYAN, BLUE, RED = '#f2f8ff', '#9dbbe8', '#6fe3ff', '#1c7fe0', '#c4122f'
GOOD, WAIT = '#74e8b4', '#ffd166'
HEAD = 84


def mix(a, b, k):
    a, b = ([int(c[i:i + 2], 16) for i in (1, 3, 5)] for c in (a, b))
    return '#%02x%02x%02x' % tuple(round(x + (y - x) * k) for x, y in zip(a, b))


def family(*names):
    have = {n.lower() for n in tkfont.families()}
    return next((n for n in names if n.lower() in have), tkfont.nametofont('TkDefaultFont').actual('family'))


def looks(root):
    """colours and fonts of all parts"""
    f = family('Segoe UI', 'Noto Sans', 'DejaVu Sans', 'Liberation Sans')
    m = family('Cascadia Mono', 'Consolas', 'Noto Sans Mono', 'DejaVu Sans Mono', 'Liberation Mono')
    font = {'text': (f, 10), 'bold': (f, 10, 'bold'), 'small': (f, 9), 'title': (f, 21, 'bold'), 'mono': (m, 9)}
    s = ttk.Style(root)
    s.theme_use('clam')
    # Tk's own file and message windows (Linux; Windows has the system's)
    s.configure('.', background=PANEL, foreground=TEXT, fieldbackground=DEEP, insertcolor=CYAN, bordercolor=LINE, lightcolor=PANEL, darkcolor=PANEL, arrowcolor=CYAN,
                troughcolor=DEEP, selectbackground=BLUE, selectforeground=TEXT, focuscolor=CYAN, font=font['text'])
    s.map('.', background=[('disabled', DEEP), ('active', BLUE)], foreground=[('disabled', LINE)])
    s.configure('TButton', background=mix(PANEL, BLUE, .45))
    s.map('TCombobox', fieldbackground=[('readonly', DEEP)], foreground=[('readonly', TEXT)])
    if not WINDOWS:
        try:  # Tk's file window without hidden files; the wrong option only loads its code
            root.tk.call('tk_getOpenFile', '-nothing')
        except tk.TclError:
            pass
        root.tk.eval('catch {set ::tk::dialog::file::showHiddenBtn 1; set ::tk::dialog::file::showHiddenVar 0}')
    root.option_add('*TCombobox*Listbox.background', DEEP)
    root.option_add('*TCombobox*Listbox.foreground', TEXT)
    s.configure('P3.TFrame', background=NIGHT)
    s.configure('Panel.TFrame', background=PANEL)
    s.configure('P3.TLabel', background=NIGHT, foreground=SOFT, font=font['small'])
    s.configure('Panel.TLabel', background=PANEL, foreground=TEXT, font=font['text'])
    s.configure('Head.TLabel', background=PANEL, foreground=CYAN, font=font['bold'])
    s.configure('P3.TEntry', fieldbackground=DEEP, foreground=TEXT, insertcolor=CYAN, bordercolor=LINE, lightcolor=DEEP, darkcolor=DEEP, padding=5,
                selectbackground=BLUE, selectforeground=TEXT)
    s.map('P3.TEntry', bordercolor=[('focus', CYAN)], lightcolor=[('focus', DEEP)])
    for box in ('Panel.TCheckbutton', 'Panel.TRadiobutton'):
        s.configure(box, background=PANEL, foreground=TEXT, font=font['text'], indicatorbackground=DEEP, indicatorforeground=CYAN,
                    upperbordercolor=LINE, lowerbordercolor=LINE, focuscolor=PANEL)
        s.map(box, background=[('active', PANEL)], foreground=[('active', CYAN)], indicatorbackground=[('active', DEEP)])
    for name, back, over, fore in (('P3.TButton', mix(PANEL, BLUE, .45), BLUE, TEXT), ('Main.TButton', CYAN, '#b5f2ff', NIGHT), ('Stop.TButton', RED, '#e8354f', TEXT)):
        s.configure(name, background=back, foreground=fore, font=font['bold' if name != 'P3.TButton' else 'text'], padding=(12, 7), borderwidth=1,
                    bordercolor=back, lightcolor=back, darkcolor=back, focuscolor=fore, relief='flat')
        s.map(name, background=[('disabled', DEEP), ('active', over)], foreground=[('disabled', mix(DEEP, SOFT, .45))],
              bordercolor=[('disabled', LINE), ('active', over)], lightcolor=[('disabled', DEEP), ('active', over)], darkcolor=[('disabled', DEEP), ('active', over)])
    s.configure('P3.Treeview', background=DEEP, fieldbackground=DEEP, foreground=TEXT, font=font['text'], rowheight=23, bordercolor=LINE, lightcolor=DEEP, darkcolor=DEEP)
    s.map('P3.Treeview', background=[('selected', BLUE)], foreground=[('selected', TEXT)])
    s.configure('P3.Treeview.Heading', background=PANEL, foreground=CYAN, font=font['bold'], padding=(6, 5), bordercolor=PANEL, lightcolor=PANEL, darkcolor=PANEL, relief='flat')
    s.map('P3.Treeview.Heading', background=[('active', PANEL)])
    s.configure('P3.Horizontal.TProgressbar', background=CYAN, troughcolor=DEEP, bordercolor=DEEP, lightcolor=CYAN, darkcolor=CYAN, thickness=6)
    s.configure('P3.Vertical.TScrollbar', background=mix(PANEL, BLUE, .4), troughcolor=DEEP, bordercolor=DEEP, arrowcolor=CYAN, lightcolor=PANEL, darkcolor=PANEL)
    s.map('P3.Vertical.TScrollbar', background=[('disabled', DEEP), ('active', BLUE)], arrowcolor=[('disabled', LINE)])
    return font


def night(c, w, h, moon):
    """a night sky with a moon (x, y, radius) on the canvas c"""
    c.delete('sky')
    for y in range(0, h, 2):
        c.create_rectangle(0, y, w, y + 2, width=0, fill=mix('#0a2a78', NIGHT, y / h), tags='sky')
    x, y, r = moon
    for i in range(9, 0, -1):
        k = r + i * r // 7
        c.create_oval(x - k, y - k, x + k, y + k, width=0, fill=mix(mix('#0a2a78', NIGHT, min(1, y / h)), '#4aa8e8', .5 * (1 - i / 10) ** 2), tags='sky')
    c.create_oval(x - r, y - r, x + r, y + r, width=0, fill='#cdf3ff', tags='sky')
    for dx, dy, q in ((-.35, -.3, .22), (.25, -.45, .13), (.3, .2, .27), (-.25, .4, .15), (-.6, .15, .11)):
        c.create_oval(x + (dx - q) * r, y + (dy - q) * r, x + (dx + q) * r, y + (dy + q) * r, width=0, fill='#a5dcf0', tags='sky')
    c.tag_lower('sky')


class Window:
    def __init__(self, root):
        self.root, self.job, self.lines = root, None, queue.Queue()
        self.asking, self.result, self.running, self.looked, self.now = False, 0, '', 0, ''
        root.title('Persona 3 FES for PSP: converter')
        try:
            from PIL import ImageTk
            from make_launcher import moon
            self.icon = [ImageTk.PhotoImage(moon(4 * n).resize((n, n))) for n in (64, 32, 16)]
            root.iconphoto(True, *self.icon)  # the same as P3-Converter.exe
        except (ImportError, tk.TclError):
            pass  # only the picture
        root.configure(bg=NIGHT)
        root.minsize(900, 640)
        self.font = looks(root)
        try:
            old = json.loads(SETTINGS.read_text())
            old = {k: x for k, x in old.items() if isinstance(x, bool if k in ('pc', 'psp_saves') else str)}
        except (OSError, ValueError, AttributeError):
            old = {}
        self.top = tk.Canvas(root, height=HEAD, highlightthickness=0, bg=NIGHT)
        self.top.pack(fill='x')
        self.top.bind('<Configure>', self.draw_top)
        f = ttk.Frame(root, padding=(14, 12, 14, 8), style='P3.TFrame')
        f.pack(fill='both', expand=True)
        f.columnconfigure(0, weight=1)

        p = ttk.Frame(f, padding=12, style='Panel.TFrame')  # the folders
        p.grid(row=0, column=0, sticky='nsew')
        p.columnconfigure(1, weight=1)
        self.v = {}
        for row, (k, label, kind) in enumerate(FIELDS):
            self.v[k] = tk.StringVar(value=old.get(k, ''))  # no folder for temporary files: convert.py takes convert_work beside the converter
            ttk.Label(p, text=label, style='Panel.TLabel').grid(row=row, column=0, sticky='w', pady=3)
            e = ttk.Entry(p, textvariable=self.v[k], style='P3.TEntry', font=self.font['text'])
            e.grid(row=row, column=1, sticky='ew', padx=8)
            e.bind('<Configure>', lambda _, e=e: e.xview_moveto(1))  # the end of a long path says more
            self.v[k].trace_add('write', lambda *_, e=e: e.after_idle(lambda: e == e.focus_get() or e.xview_moveto(1)))
            ttk.Button(p, text='Browse', style='P3.TButton', command=lambda k=k, kind=kind: self.browse(k, kind)).grid(row=row, column=2, pady=3)
        self.v['pc'] = tk.BooleanVar(value=old.get('pc', False))
        ttk.Checkbutton(p, text='For PPSSPP on this computer (uses the image itself; does not fit on a memory card)', style='Panel.TCheckbutton',
                        variable=self.v['pc']).grid(row=4, column=0, columnspan=3, sticky='w', pady=(6, 0))
        self.v['psp_saves'] = tk.BooleanVar(value=old.get('psp_saves', True))
        ttk.Checkbutton(p, text="The PSP's own save screen (off: the save window of the game)", style='Panel.TCheckbutton',
                        variable=self.v['psp_saves']).grid(row=5, column=0, columnspan=3, sticky='w', pady=(2, 0))
        size = old.get('screen', 'wide')
        self.v['screen'] = tk.StringVar(value=size if size in SCREENS else 'wide')
        row = ttk.Frame(p, style='Panel.TFrame')
        row.grid(row=6, column=0, columnspan=3, sticky='w', pady=(4, 0))
        ttk.Label(row, text='Picture:', style='Panel.TLabel').pack(side='left')
        for k, t in SCREENS.items():
            ttk.Radiobutton(row, text=t, value=k, style='Panel.TRadiobutton', variable=self.v['screen']).pack(side='left', padx=(10, 0))

        m = ttk.Frame(f, padding=12, style='Panel.TFrame')  # the PSP menu
        m.grid(row=0, column=1, sticky='nsew', padx=(12, 0))
        ttk.Label(m, text='In the PSP menu', style='Head.TLabel').pack(anchor='w')
        self.screen = tk.Canvas(m, width=240, height=136, highlightthickness=1, highlightbackground=LINE, bg=DEEP)
        self.screen.pack(pady=(6, 4))
        self.shown = ttk.Label(m, style='Panel.TLabel', width=30, anchor='center')
        self.shown.pack()
        self.heard = ttk.Label(m, style='Panel.TLabel', width=30, anchor='center')
        self.heard.pack()
        two = ttk.Frame(m, style='Panel.TFrame')
        two.pack(fill='x', pady=(6, 0))
        self.choose = ttk.Button(two, text='Background ...', style='P3.TButton', command=self.backgrounds)
        self.choose.pack(side='left', fill='x', expand=True, padx=(0, 6))
        self.choose_music = ttk.Button(two, text='Music ...', style='P3.TButton', command=self.musics)
        self.choose_music.pack(side='left', fill='x', expand=True)
        self.player, self.songs = Player(), None
        self.after = None  # what to do when the running job is done
        bg = old.get('background', '')
        self.v['background'] = tk.StringVar(value=bg if bg in BACKGROUNDS or bg and Path(bg).is_file() else '')

        song = old.get('music', '')
        self.v['music'] = tk.StringVar(value=song if song in MUSIC or song == 'none' or song and Path(song).is_file() else '')
        self.v['music_start'] = tk.StringVar(value=old.get('music_start', '0') if second(old.get('music_start', '0')) is not None else '0')
        self.show_music()

        self.list = ttk.Treeview(f, columns=('what', 'state'), height=len(convert.STEPS), selectmode='extended', style='P3.Treeview')
        for c, t, w in (('#0', 'Step', 110), ('what', 'Makes', 230), ('state', 'State', 420)):
            self.list.heading(c, text=t, anchor='w')
            self.list.column(c, width=w, stretch=c == 'state')
        for s in convert.STEPS:
            self.list.insert('', 'end', iid=s, text=s, values=(WHAT[s], ''))
        for t, c in (('ok', GOOD), ('todo', TEXT), ('now', CYAN), ('left', WAIT)):
            self.list.tag_configure(t, foreground=c)
        self.list.grid(row=1, column=0, columnspan=2, sticky='nsew', pady=(12, 0))
        b = ttk.Frame(f, style='P3.TFrame')
        b.grid(row=2, column=0, columnspan=2, sticky='ew', pady=10)
        self.buttons = [ttk.Button(b, text='Make what is missing', style='Main.TButton', command=self.start_all),
                        ttk.Button(b, text='Make the selected steps again', style='P3.TButton', command=self.start_selected),
                        ttk.Button(b, text='Build the program', style='P3.TButton', command=self.build),
                        ttk.Button(b, text='Check', style='P3.TButton', command=self.check), self.choose, self.choose_music]
        for x in self.buttons[:-2]:
            x.pack(side='left', padx=(0, 8))
        self.stop = ttk.Button(b, text='Stop', style='Stop.TButton', command=self.cancel, state='disabled')
        self.stop.pack(side='right')
        self.bar = ttk.Progressbar(f, style='P3.Horizontal.TProgressbar', maximum=1)
        self.bar.grid(row=3, column=0, columnspan=2, sticky='ew', pady=(0, 8))
        t = ttk.Frame(f, style='P3.TFrame')
        t.grid(row=4, column=0, columnspan=2, sticky='nsew')
        t.columnconfigure(0, weight=1)
        t.rowconfigure(0, weight=1)
        self.log = tk.Text(t, height=6, state='disabled', wrap='word', bg=DEEP, fg=SOFT, font=self.font['mono'], relief='flat', padx=10, pady=8,
                           highlightthickness=0, selectbackground=BLUE, selectforeground=TEXT)
        self.log.grid(row=0, column=0, sticky='nsew')
        roll = ttk.Scrollbar(t, command=self.log.yview, style='P3.Vertical.TScrollbar')
        roll.grid(row=0, column=1, sticky='ns')
        self.log.configure(yscrollcommand=roll.set)
        f.rowconfigure(4, weight=1)
        ttk.Label(f, text='Everything is made from your own disc and stays on this computer. Do not share the result.', style='P3.TLabel').grid(
            row=5, column=0, columnspan=2, sticky='w', pady=(8, 0))
        self.state('Ready')
        root.update_idletasks()
        root.geometry(f'{max(980, root.winfo_reqwidth())}x{min(root.winfo_reqheight() + 60, root.winfo_screenheight() - 90)}')
        self.show_background()
        root.protocol('WM_DELETE_WINDOW', self.close)
        root.after(100, self.poll)
        if self.v['out'].get() and Path(self.v['out'].get()).is_dir():
            self.check()

    def draw_top(self, e=None):
        c, w = self.top, self.top.winfo_width()
        night(c, w, HEAD, (w - 78, 43, 29))
        c.delete('front')
        for x, wide, colour in ((0, 10, CYAN), (16, 4, BLUE)):  # slanted bars at the left
            c.create_polygon(x + 26, 0, x + 26 + wide, 0, x + wide, HEAD, x, HEAD, fill=colour, width=0, tags='front')
        c.create_text(58, 32, text='PERSONA 3 FES', anchor='w', fill=TEXT, font=self.font['title'], tags='front')
        c.create_text(58, 61, text='PSP converter', anchor='w', fill=CYAN, font=self.font['bold'], tags='front')
        c.create_text(w - 142, 43, text=self.now, anchor='e', fill=TEXT, font=self.font['bold'], tags='front')

    def state(self, text):
        self.now = text
        self.draw_top()

    def step(self, s, text, kind):
        self.list.set(s, 'state', {'ok': '\u2713  ', 'todo': '\u25cb  ', 'now': '\u25b6  ', 'left': '!  '}[kind] + text)
        self.list.item(s, tags=(kind,))

    def values(self):
        for k, *_ in FIELDS:
            t = self.v[k].get()
            clean = t.strip().strip('"\'').strip()  # Windows copies a path with quotes
            if clean.startswith('~'):
                clean = os.path.expanduser(clean)
            if clean != t:
                self.v[k].set(clean)
        return {k: x.get() for k, x in self.v.items()}

    def ask_path(self, title, patterns=None, parent=None):
        """a file (patterns: its name and endings) or a folder, with the file window of the desktop; Tk's own one is the last choice on Linux"""
        if not WINDOWS:
            kde = 'KDE' in os.environ.get('XDG_CURRENT_DESKTOP', '')
            here = str(Path.home())
            ways = {'kdialog': ['kdialog', '--title', title] + (['--getopenfilename', here, f'{" ".join(patterns[1])}|{patterns[0]}'] if patterns
                                                               else ['--getexistingdirectory', here]),
                    'zenity': ['zenity', '--file-selection', '--title', title] + ([f'--file-filter={patterns[0]} | {" ".join(patterns[1])}', '--file-filter=* | *']
                                                                                 if patterns else ['--directory'])}
            for name in sorted(ways, reverse=not kde):
                if not shutil.which(name):
                    continue
                if self.asking:
                    return ''
                self.asking = True
                try:  # with a portal GTK shows the file window of the desktop, KDE's for example
                    p = subprocess.Popen(ways[name], stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True, env={**os.environ, 'GDK_DEBUG': 'portals'}, cwd=here)
                    while p.poll() is None:
                        try:
                            self.root.update()
                            self.root.winfo_exists()
                        except tk.TclError:  # the converter was closed meanwhile
                            p.terminate()
                            return ''
                        time.sleep(.02)
                    out = p.stdout.read().strip('\n')
                    if p.returncode in (0, 1):  # 1: cancelled
                        return out if p.returncode == 0 else ''
                except OSError:
                    pass
                finally:
                    self.asking = False
        o = {'title': title, 'parent': parent or self.root, 'initialdir': str(Path.home())}
        if patterns:
            return filedialog.askopenfilename(filetypes=[(patterns[0], ' '.join(patterns[1])), ('All files', '*')], **o)
        return filedialog.askdirectory(**o)

    def browse(self, k, kind):
        p = self.ask_path(dict((f[0], f[1]) for f in FIELDS)[k], ('Disc image', ('*.iso', '*.ISO')) if kind == 'file' else None)
        if not p:
            return
        self.v[k].set(p)
        if k == 'out':
            self.own_folder()
        if self.v['out'].get().strip():
            self.check()

    def own_folder(self):
        """never in between other files: a folder chosen or typed that holds something else gets a P3FESPSP of its own"""
        t = self.values()['out']
        d = Path(t)
        try:
            if t and d.name != 'P3FESPSP' and d.is_dir() and any(d.iterdir()) and not (d / 'convert.json').exists():
                self.v['out'].set(str(d / 'P3FESPSP'))
                self.say(f'There are other files in {d}: the game gets a folder of its own, {d / "P3FESPSP"}\n')
        except OSError:
            pass

    def say(self, t):
        self.log.configure(state='normal')
        self.log.insert('end', t)
        self.log.see('end')
        self.log.configure(state='disabled')

    def start_all(self):
        """everything that is not there: first the program itself when it was never built, then the game folder"""
        state, v = self.states(), self.values()
        if state is None:
            return
        steps = [s for s in convert.STEPS if state[s] and (s != 'models' or models_possible())]
        if not steps:
            self.say('Nothing to do: everything is there.\n')
            return
        if not v['iso'] or not Path(v['iso']).is_file():
            messagebox.showinfo('No disc image', 'Choose the image of your disc first (.iso).')
            return
        p = program_folder(v)
        if (p / 'EBOOT.PBP').exists() and convert.old_program(p) and state['program'] != convert.OTHER_DISC and not self.same_folder(v):
            yes = messagebox.askyesnocancel('Older program', 'The program was built by another version of this converter.\n\n'
                                            'Yes: build the current one first (a few minutes)\nNo: go on with the one that is there')
            if yes is None:
                return
            if yes:
                self.after = self.after_build
                self.launch(self.build_command(v), v)
                return
        other = state['program'] == convert.OTHER_DISC  # the old program would refuse the new data
        build = other or 'program' in steps and not (p / 'EBOOT.PBP').exists() or 'models' in steps and not (p / 'test_program' / 'EBOOT.PBP').exists()
        if not build:
            self.start(steps, False)
            return
        if self.same_folder(v) or not messagebox.askyesno('Make the game', 'The program is built first, then the game folder is made.\n\n'
                'The first time this downloads the PSP compiler (177 MB' + (', and 105 MB for Windows' if WINDOWS else '') + ') and some source code from GitHub. '
                'All together it takes about 13 minutes on a fast computer and 9 GB of disk space. "Stop" is possible at any time; the next run goes on from there.\n\nStart?'):
            return
        self.after = self.after_build
        self.launch(self.build_command(v), v)

    def after_build(self):
        self.after = None
        if self.result:
            return  # the log says why
        state = self.states()
        steps = [s for s in convert.STEPS if state and state[s] and (s != 'models' or models_possible())]
        if steps:
            self.start(steps, False)

    def build_command(self, v):
        c = [*PYTHON, '-u', str(HERE / 'build_eboot.py'), '--iso', v['iso'], '--out', str(program_folder(v))]
        return c + (['--test-program'] if models_possible() else [])

    def same_folder(self, v):
        if v['out'] and program_folder(v).resolve() == Path(v['out']).resolve():
            messagebox.showinfo('Same folder', 'The program needs a folder of its own, not the game folder.')
            return True
        return False

    def start_selected(self):
        steps = [s for s in convert.STEPS if s in self.list.selection()]
        if not steps:
            messagebox.showinfo('Nothing selected', 'Select one or more steps in the list first.')
            return
        self.start(steps, True)

    def build(self):
        """build_eboot.py into the program folder; the step "program" then copies it into the game folder"""
        v = self.values()
        if not v['iso']:
            messagebox.showinfo('No disc image', 'Choose the disc image first: the program is made from it.')
            return
        if self.same_folder(v):
            return
        if messagebox.askyesno('Build the program', 'The first time this downloads the PSP compiler (177 MB) and the source of p3fes-decomp from GitHub, '
                               f'then compiles for a few minutes.\n\nThe result goes to {program_folder(v)}. Go on?'):
            self.launch(self.build_command(v), v)

    def menu(self):
        return Path(self.v['work'].get().strip() or convert.ROOT.parent / 'convert_work') / 'menu'

    def show_background(self):
        """the small PSP screen: the chosen picture with icon and title, or a drawn night before there is one"""
        n, c, m = self.v['background'].get(), self.screen, self.menu()
        self.shown.configure(text=BACKGROUNDS[n]['title'] if n in BACKGROUNDS else Path(n).name if n else 'Last choice, or Blue moon')
        c.delete('all')
        c.pictures = []

        def put(x, y, half=True, **k):
            im = tk.PhotoImage(master=c, **k)
            c.pictures.append(im.subsample(2) if half else im)
            c.create_image(x, y, image=c.pictures[-1], anchor='nw')
        try:
            if n and n not in BACKGROUNDS:
                import io, make_xmb
                b = io.BytesIO()
                make_xmb.own_picture(n).save(b, 'PNG')
                put(1, 1, data=b.getvalue())
            else:
                put(1, 1, file=str(m / 'PIC1.PNG' if not n else m / 'backgrounds' / f'{n}.png'))
            put(13, 49, file=str(m / 'icons' / f'{BACKGROUNDS.get(n, {}).get("icon", "blue")}.png'))
        except (tk.TclError, ImportError, ValueError, OSError):
            if not c.pictures:
                night(c, 242, 138, (190, 48, 26))
                c.create_text(121, 116, text='made from your disc', fill=SOFT, font=self.font['small'])
                return
        c.create_text(92, 66, text='Persona 3 FES', anchor='w', fill='#000000', font=self.font['small'])
        c.create_text(91, 65, text='Persona 3 FES', anchor='w', fill='#ffffff', font=self.font['small'])

    def backgrounds(self):
        """the pictures to choose from; they are made from the disc the first time"""
        v = self.values()
        small = self.menu() / 'small'
        there = [n for n in BACKGROUNDS if (small / f'{n}.png').exists()]
        if len(there) < len(BACKGROUNDS) and not self.after:
            if not v['iso'] and not there:
                messagebox.showinfo('No disc image', 'Choose the disc image first: the pictures are made from it.')
                return
            if v['iso']:
                self.after = self.backgrounds
                c = [*PYTHON, '-u', str(HERE / 'convert.py'), '--iso', v['iso'], '--backgrounds']
                self.launch(c + (['--work', v['work']] if v['work'] else []), v)
                return
        self.after = None
        if not there:
            return  # the log says why
        w = tk.Toplevel(self.root)
        w.title('Background of the PSP menu')
        w.transient(self.root)
        w.configure(bg=NIGHT, padx=12, pady=10)
        w.resizable(False, False)
        w.pictures = [tk.PhotoImage(master=w, file=str(small / f'{n}.png')) for n in there]  # Tk forgets pictures nobody holds

        def pick(n):
            self.v['background'].set(n)
            self.show_background()
            w.destroy()
            if self.v['out'].get():
                self.check()
            self.say(f'Background: {self.shown.cget("text")}. "Make what is missing" puts it into the program.\n')

        def own():
            p = self.ask_path('A picture of your own', ('Pictures', ('*.png', '*.jpg', '*.jpeg', '*.webp', '*.bmp')), w)
            if p and w.winfo_exists():
                pick(p)
        tk.Label(w, text='Choose a background', bg=NIGHT, fg=TEXT, font=self.font['bold']).grid(row=0, column=0, columnspan=4, sticky='w', pady=(0, 6))
        chosen = self.v['background'].get()
        w.tiles = {}
        for i, n in enumerate(there):
            rest = CYAN if n == chosen else PANEL
            t = tk.Button(w, image=w.pictures[i], text=BACKGROUNDS[n]['title'], compound='top', command=lambda n=n: pick(n), bg=PANEL, fg=CYAN if n == chosen else TEXT,
                          activebackground=BLUE, activeforeground=TEXT, font=self.font['small'], relief='flat', bd=0, padx=5, pady=5, cursor='hand2',
                          highlightthickness=2, highlightbackground=rest, highlightcolor=CYAN)
            t.bind('<Enter>', lambda e, t=t: t.configure(highlightbackground=CYAN))
            t.bind('<Leave>', lambda e, t=t, rest=rest: t.configure(highlightbackground=rest))
            t.grid(row=1 + i // 4, column=i % 4, padx=4, pady=4, sticky='nsew')
            w.tiles[n] = t
        ttk.Button(w, text='A picture of your own ...', style='P3.TButton', command=own).grid(row=2 + (len(there) - 1) // 4, column=0, columnspan=4, pady=(10, 2))
        w.bind('<Escape>', lambda e: w.destroy())
        self.picker = w

    def show_music(self):
        n, s = self.v['music'].get(), second(self.v['music_start'].get()) or 0
        t = 'Last choice, or title screen' if not n else 'no music' if n == 'none' else MUSIC[n]['title'] if n in MUSIC else Path(n).name
        self.heard.configure(text='\u266a ' + (t if len(t) < 27 else t[:25] + '\u2026') + (f', {int(s // 60)}:{int(s % 60):02}' if s and n != 'none' else ''))

    def musics(self):
        """the music to choose from, with a player: what is heard is what the menu will play"""
        if self.songs and self.songs.winfo_exists():
            self.songs.lift()
            return
        w = self.songs = tk.Toplevel(self.root)
        w.title('Music of the PSP menu')
        w.transient(self.root)
        w.configure(bg=NIGHT, padx=12, pady=10)
        w.resizable(False, False)
        tk.Label(w, text='Choose the music', bg=NIGHT, fg=TEXT, font=self.font['bold']).grid(row=0, column=0, sticky='w')
        tk.Label(w, text='The menu plays about 17 seconds of it, again and again.', bg=NIGHT, fg=SOFT, font=self.font['small']).grid(row=1, column=0, sticky='w', pady=(0, 6))
        w.list = ttk.Treeview(w, columns=('long',), height=14, selectmode='browse', style='P3.Treeview')
        w.list.heading('#0', text='From your disc', anchor='w')
        w.list.heading('long', text='Length', anchor='e')
        w.list.column('#0', width=330)
        w.list.column('long', width=80, anchor='e', stretch=False)
        for n, b in MUSIC.items():
            w.list.insert('', 'end', iid=n, text=b['title'], values=(f'{b["seconds"] // 60}:{b["seconds"] % 60:02}',))
        w.list.insert('', 'end', iid='none', text='No music', values=('',))
        w.list.grid(row=2, column=0, sticky='ew')
        roll = ttk.Scrollbar(w, command=w.list.yview, style='P3.Vertical.TScrollbar')
        roll.grid(row=2, column=1, sticky='ns')
        w.list.configure(yscrollcommand=roll.set)
        w.start = tk.StringVar(value=self.v['music_start'].get())
        w.own = w.last = ''

        def own(p=None):
            p = p or self.ask_path('A sound file of your own', ('Sound files', ('*.mp3', '*.wav', '*.flac', '*.ogg', '*.opus', '*.m4a', '*.aac', '*.wma')), w)
            if not p or not w.winfo_exists():
                return
            if w.list.exists('own'):
                w.list.delete('own')
            w.own = p
            w.list.insert('', 0, iid='own', text=Path(p).name, values=('own file',))
            pick('own')

        def another(_):
            n = (w.list.selection() or ('',))[0]
            if n != w.last:
                w.last = n
                w.start.set('0')  # the start belongs to the song

        def pick(n):
            w.list.selection_set(n)
            w.list.focus(n)
            w.list.see(n)

        def chosen():
            """(music, start) as they are set in this window; None after a message"""
            n = (w.list.selection() or ('',))[0]
            if not n:
                messagebox.showinfo('No music chosen', 'Choose a line of the list first.', parent=w)
                return None
            s = second(w.start.get())
            if s is None:
                messagebox.showinfo('Start', 'The start is a number of seconds (42.5) or minutes and seconds (1:12).', parent=w)
                return None
            if n in MUSIC and s > MUSIC[n]['seconds'] - 5:
                messagebox.showinfo('Start', f'"{MUSIC[n]["title"]}" is only {w.list.set(n, "long")} long; start at least 5 seconds before its end.', parent=w)
                return None
            return w.own if n == 'own' else n, w.start.get().strip() or '0'

        def listen():
            c = chosen()
            if not c or c[0] == 'none' or self.job:
                return
            v = self.values()
            if not v['iso'] and not (self.menu().parent / 'disc' / 'checked.json').exists():
                messagebox.showinfo('No disc image', 'Choose the disc image first: the music is taken from it.', parent=w)
                return
            self.player.stop()
            self.after = heard
            self.launch([*PYTHON, '-u', str(HERE / 'convert.py'), '--listen', *music_options({'music': c[0], 'music_start': c[1]}),
                         *(['--iso', v['iso']] if v['iso'] else []), *(['--work', v['work']] if v['work'] else [])], v)

        def heard():
            self.after = None
            if self.result:
                if w.winfo_exists() and not self.stopped:
                    messagebox.showinfo('Music', 'This music cannot be played. The lines at the bottom of the converter say why.', parent=w)
                return
            f = self.menu() / 'listen.wav'
            if w.winfo_exists() and not self.player.play(f):
                self.say(f'No player was found on this computer; the music is in {f}\n')

        def use():
            c = chosen()
            if not c:
                return
            self.v['music'].set(c[0])
            self.v['music_start'].set(c[1])
            self.show_music()
            close()
            if self.v['out'].get() and not self.job:
                self.check()
            self.say(f'Music: {self.heard.cget("text")[2:]}. "Make what is missing" puts it into the program.\n')

        def close():
            self.player.stop()
            w.destroy()
        r = ttk.Frame(w, style='P3.TFrame')
        r.grid(row=3, column=0, columnspan=2, sticky='ew', pady=(8, 0))
        ttk.Label(r, text='Start at (seconds, or 1:12)', style='P3.TLabel').pack(side='left')
        ttk.Entry(r, textvariable=w.start, width=7, style='P3.TEntry', font=self.font['text']).pack(side='left', padx=8)
        ttk.Button(r, text='\u25b6 Listen', style='P3.TButton', command=listen).pack(side='left')
        ttk.Button(r, text='\u25a0 Quiet', style='P3.TButton', command=self.player.stop).pack(side='left', padx=(6, 0))
        r = ttk.Frame(w, style='P3.TFrame')
        r.grid(row=4, column=0, columnspan=2, sticky='ew', pady=(10, 0))
        ttk.Button(r, text='A file of your own ...', style='P3.TButton', command=own).pack(side='left')
        ttk.Button(r, text='Use this music', style='Main.TButton', command=use).pack(side='right')
        now = self.v['music'].get()
        if now and now not in MUSIC and now != 'none':
            own(now)
        else:
            pick(now or next(iter(MUSIC)))
        w.last = w.list.selection()[0]
        w.list.bind('<<TreeviewSelect>>', another)
        w.list.bind('<Double-1>', lambda e: w.list.identify_row(e.y) and listen())
        w.list.bind('<Return>', lambda e: listen())
        w.bind('<Escape>', lambda e: close())
        w.protocol('WM_DELETE_WINDOW', close)
        w.do = {'own': own, 'pick': pick, 'listen': listen, 'use': use}  # for tests

    def states(self):
        """step -> '' (ok) or the reason to make it; None: no folder given"""
        self.own_folder()
        v = self.values()
        if not v['out']:
            messagebox.showinfo('No game folder', 'Choose the game folder first.')
            return None
        a = argparse_like(v)
        try:
            state = convert.load_state(a.out)
        except ValueError:
            state = {}
        try:
            return self.with_age({s: convert.fresh(s, state, a.out, a) for s in convert.STEPS}, a.program)
        except convert.Stop as e:  # an own picture or sound file was moved
            for k, known in (('background', BACKGROUNDS), ('music', (*MUSIC, 'none'))):
                if v[k] and v[k] not in known and not Path(v[k]).is_file():
                    self.v[k].set('')
                    setattr(a, k, None)
            self.show_background()
            self.show_music()
            self.say(f'{e}\n')
            return self.with_age({s: convert.fresh(s, state, a.out, a) for s in convert.STEPS}, a.program)

    @staticmethod
    def with_age(state, program):
        if state['program'] in ('', 'another build') and convert.old_program(program):
            state['program'] = 'old: built by another version of this converter'
        return state

    def check(self):
        state = self.states()
        for s, why in (state or {}).items():
            note = 'optional; needs PPSSPPHeadless, see README' if s == 'models' and why and not models_possible() else ''
            self.step(s, 'ok' if not why else f'{why} ({note})' if note else why, 'ok' if not why else 'todo')

    def start(self, steps, force):
        self.own_folder()
        v = self.values()
        if not v['out']:
            messagebox.showinfo('No game folder', 'Choose the game folder first.')
            return
        self.launch(command(v, steps, force), v, len(steps))

    def launch(self, cmd, v, steps=0):
        """steps: how many steps the job reports, for the bar; 0: it only shows that something runs"""
        if self.job:
            return
        try:
            SETTINGS.parent.mkdir(parents=True, exist_ok=True)
            SETTINGS.write_text(json.dumps(v, indent=1) + '\n')
        except OSError as e:
            self.say(f'(settings not kept: {e})\n')
        self.stopped = False
        own = {'creationflags': subprocess.CREATE_NO_WINDOW} if WINDOWS else {'start_new_session': True}  # its own group: Stop reaches ffmpeg as well
        self.job = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, encoding='utf-8', errors='replace', **own)
        for x in self.buttons:
            x.configure(state='disabled')
        self.stop.configure(state='normal')
        self.state('Working ...')
        self.bar.configure(mode='determinate' if steps else 'indeterminate', maximum=steps or 100, value=0)
        if not steps:
            self.bar.start(25)  # one point of the 100 each time: 2.5 s from end to end
        threading.Thread(target=self.read, args=(self.job,), daemon=True).start()

    def read(self, job):
        for l in job.stdout:
            self.lines.put(l)
        self.lines.put(job.wait())

    def poll(self):
        try:
            self.news()
        finally:  # whatever goes wrong in there, the window goes on
            self.root.after(100, self.poll)

    def news(self):
        while not self.lines.empty():
            l = self.lines.get()
            if isinstance(l, int):
                self.result, self.running = l, ''
                self.bar.stop()
                self.bar.configure(mode='determinate', maximum=1, value=int(not l))
                self.state('Finished' if not l else 'Stopped' if self.stopped or l < 0 or l == 130 else 'Not finished')
                self.say('Finished.\n' if not l else 'Stopped; the next run goes on from here.\n' if self.stopped or l < 0 or l == 130 else 'Not finished, see above.\n')
                self.job = None
                for x in self.buttons:
                    x.configure(state='normal')
                self.stop.configure(state='disabled')
                if self.v['out'].get():
                    self.check()
                self.show_background()
                if self.after:
                    self.after()
                continue
            self.say(l)
            if l.endswith(' ...\n') and l[0] != ' ' and ':' not in l:  # build_eboot.py says what it does
                self.state(l[0].upper() + l[1:].strip())
            step = l.split(' ')[0]
            if step in convert.STEPS:
                text = l[len(step):].strip()
                ended = text == 'ok' or text.startswith(('done', 'left out'))
                self.step(step, text, 'now' if not ended else 'left' if text.startswith('left') else 'ok')
                self.running = '' if ended else step
                if ended:
                    self.bar.step(.999)  # a full bar would begin again
                else:
                    self.state(f'Making: {WHAT[step]}')
        if self.running and time.time() - self.looked > 1:
            self.looked = time.time()
            self.count()

    def count(self):
        """how far a long step is: its log says "3500/13231" (sounds) or has a line for every film"""
        log = self.menu().parent / 'logs' / f'{self.running}.log'
        try:
            with log.open('rb') as f:
                f.seek(max(0, log.stat().st_size - 6000))
                t = f.read().decode(errors='replace')
        except OSError:
            return
        n = re.findall(r'^(\d+)/(\d+)\s*$', t, re.M)
        if n and int(n[-1][1]):
            self.step(self.running, f'making it: {100 * int(n[-1][0]) // int(n[-1][1])}%', 'now')
        elif self.running == 'movies':
            self.step('movies', f'making it: {len(list((self.menu().parent / "movies").glob("*.p4v")))} films ready', 'now')

    def cancel(self):
        if self.job:
            self.stopped = True
            if WINDOWS:  # the job and everything it started
                subprocess.run(['taskkill', '/T', '/F', '/PID', str(self.job.pid)], creationflags=subprocess.CREATE_NO_WINDOW, capture_output=True)
                return
            try:
                os.killpg(self.job.pid, signal.SIGTERM)
            except ProcessLookupError:
                pass  # it ended just now

    def close(self):
        if self.job:
            if not messagebox.askyesno('Still working', 'Stop the conversion and close? The next run goes on from here.'):
                return
            self.cancel()
        self.player.stop()
        self.root.destroy()


def argparse_like(v):
    class A:
        out = Path(v['out'])
        image = convert.image_of(Path(v['iso'])) if v['iso'] else None
        elf = convert.iso_program(Path(v['iso'])) if image else None
        program = program_folder(v)
        pc = v['pc']
        background = v['background'] or None
        music, music_start = v['music'] or None, second(v['music_start']) or 0
        save_screen = 'psp' if v['psp_saves'] else 'game'
        screen = v['screen']
    return A


def main():
    try:
        root = tk.Tk()
    except tk.TclError as e:
        sys.exit(f'convert_gui.py: no window can be opened ({e}); use tools/convert.py')
    Window(root)
    root.mainloop()


if __name__ == '__main__':
    main()
