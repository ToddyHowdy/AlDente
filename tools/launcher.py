#!/usr/bin/env python3
"""Al Dente's desktop launcher. Tk is the only additional GUI dependency."""
from __future__ import annotations

import json
from pathlib import Path
import queue
import re
import shutil
import signal
import subprocess
import sys
import threading
import tkinter as tk
from tkinter import filedialog, messagebox, ttk

ROOT = Path(__file__).resolve().parents[1]
PYTHON = sys.executable
BG = '#181b22'
PANEL = '#232832'
TEXT = '#f3f4f6'
MUTED = '#a4aebc'
ACCENT = '#bd5142'


def game_appid(game):
    """Use the installed Steam manifest, never guess which game to launch."""
    for path in sorted(game.parent.parent.glob('appmanifest_*.acf')):
        text = path.read_text(encoding='utf-8', errors='replace')
        name = re.search(r'"installdir"\s*"([^"\n]+)"', text)
        appid = re.search(r'"appid"\s*"([0-9]+)"', text)
        if name and appid and name[1] == game.name:
            return appid[1]
    raise ValueError('Steam manifest not found. Use Start renderer only and launch the game in Steam.')


def steam_command(game):
    uri = 'steam://rungameid/' + game_appid(game)
    if shutil.which('xdg-open'):
        return ['xdg-open', uri]
    if shutil.which('steam'):
        return ['steam', uri]
    raise ValueError('No Steam URI handler found. Start the game manually.')


def launch_arguments(game, vsync, mips, skins):
    flags = []
    if vsync:
        flags.append('--vsync')
    if not mips:
        flags.append('--no-mips')
    if not skins:
        flags.append('--no-live-skins')
    return [PYTHON, '-u', str(ROOT / 'tools/session.py'), '--game', str(game), '--', *flags]


class Launcher:
    def __init__(self, root):
        self.root = root
        root.title('Al Dente · Launcher')
        root.geometry('840x700')
        root.minsize(680, 620)
        root.configure(bg=BG)
        root.protocol('WM_DELETE_WINDOW', self.close)
        self.events = queue.Queue()
        self.child = None
        self.job = None
        self.closing = False
        self.after_prepare = None
        self.game = tk.StringVar()
        self.vsync = tk.BooleanVar(value=False)
        self.mips = tk.BooleanVar(value=True)
        self.skins = tk.BooleanVar(value=True)
        self.summary = tk.StringVar(value='Select your Garfield Kart installation.')
        self.state = tk.StringVar(value='Ready')
        self.configure_style()
        self.build_ui()
        try:
            found = subprocess.check_output([PYTHON, str(ROOT / 'tools/find_game.py')], text=True, stderr=subprocess.DEVNULL).strip()
            self.game.set(found)
        except (OSError, subprocess.CalledProcessError):
            pass
        self.refresh()
        root.after(100, self.poll)

    def configure_style(self):
        style = ttk.Style(self.root)
        style.theme_use('clam')
        style.configure('TFrame', background=BG)
        style.configure('Panel.TFrame', background=PANEL)
        style.configure('TLabel', background=BG, foreground=TEXT, font=('Sans', 10))
        style.configure('Panel.TLabel', background=PANEL, foreground=TEXT)
        style.configure('Muted.TLabel', background=PANEL, foreground=MUTED)
        style.configure('TCheckbutton', background=PANEL, foreground=TEXT, padding=4)
        style.map('TCheckbutton', background=[('active', PANEL)], foreground=[('active', TEXT), ('disabled', MUTED)])
        style.configure('TButton', background='#343b47', foreground=TEXT, padding=(12, 9), borderwidth=0)
        style.map('TButton', background=[('active', '#465061'), ('disabled', PANEL)], foreground=[('disabled', MUTED)])
        style.configure('Accent.TButton', background=ACCENT, foreground='white', font=('Sans', 11, 'bold'))
        style.map('Accent.TButton', background=[('active', '#d26353'), ('disabled', PANEL)])
        style.configure('TEntry', fieldbackground=BG, foreground=TEXT, insertcolor=TEXT, padding=7)
        style.configure('Horizontal.TProgressbar', troughcolor=BG, background='#6ab48a', borderwidth=0, thickness=8)

    def build_ui(self):
        frame = ttk.Frame(self.root, padding=24)
        frame.pack(fill='both', expand=True)
        tk.Label(frame, text='AL DENTE', bg=BG, fg=TEXT, font=('Sans', 30, 'bold')).pack(anchor='w')
        tk.Label(frame, text='Independent Vulkan renderer  /  0.0.5', bg=BG, fg=MUTED, font=('Sans', 11)).pack(anchor='w', pady=(0, 20))
        panel = ttk.Frame(frame, style='Panel.TFrame', padding=16)
        panel.pack(fill='x', pady=(0, 12))
        ttk.Label(panel, text='GAME INSTALLATION', style='Muted.TLabel').pack(anchor='w')
        row = ttk.Frame(panel, style='Panel.TFrame')
        row.pack(fill='x', pady=(8, 0))
        self.path_entry = ttk.Entry(row, textvariable=self.game)
        self.path_entry.pack(side='left', fill='x', expand=True)
        self.path_entry.bind('<Return>', lambda _: self.refresh())
        self.browse_button = ttk.Button(row, text='Browse', command=self.browse)
        self.browse_button.pack(side='left', padx=(8, 0))
        self.refresh_button = ttk.Button(row, text='Check', command=self.refresh)
        self.refresh_button.pack(side='left', padx=(6, 0))
        panel = ttk.Frame(frame, style='Panel.TFrame', padding=16)
        panel.pack(fill='x', pady=(0, 12))
        ttk.Label(panel, text='ASSET PREPARATION', style='Muted.TLabel').pack(anchor='w')
        ttk.Label(panel, textvariable=self.summary, style='Panel.TLabel', wraplength=680).pack(anchor='w', pady=(8, 6))
        self.progress = ttk.Progressbar(panel, mode='determinate', maximum=1)
        self.progress.pack(fill='x', pady=(0, 10))
        row = ttk.Frame(panel, style='Panel.TFrame')
        row.pack(fill='x')
        self.prepare_button = ttk.Button(row, text='Prepare assets', command=self.prepare)
        self.prepare_button.pack(side='left')
        self.rebuild_button = ttk.Button(row, text='Rebuild cache', command=self.rebuild)
        self.rebuild_button.pack(side='left', padx=8)
        self.cancel_button = ttk.Button(row, text='Stop', command=self.cancel, state='disabled')
        self.cancel_button.pack(side='right')
        settings = ttk.Frame(frame, style='Panel.TFrame', padding=12)
        settings.pack(fill='x', pady=(0, 12))
        for name, value in [('VSync', self.vsync), ('Mipmaps', self.mips), ('Live animations', self.skins)]:
            ttk.Checkbutton(settings, text=name, variable=value).pack(side='left', padx=(0, 18))
        self.play_button = ttk.Button(frame, text='Play Garfield Kart', style='Accent.TButton', command=lambda: self.play(True))
        self.play_button.pack(fill='x')
        self.viewer_button = ttk.Button(frame, text='Start renderer only', command=lambda: self.play(False))
        self.viewer_button.pack(fill='x', pady=(6, 12))
        ttk.Label(frame, textvariable=self.state).pack(anchor='w', pady=(0, 5))
        self.log = tk.Text(frame, height=6, bg='#101218', fg=MUTED, insertbackground=TEXT, relief='flat', font=('Monospace', 9), padx=10, pady=8, state='disabled')
        self.log.pack(fill='both', expand=True)

    def append(self, text):
        self.log.configure(state='normal')
        self.log.insert('end', text.rstrip() + '\n')
        # Bound the display, not the actual subprocess output.
        if int(self.log.index('end-1c').split('.')[0]) > 500:
            self.log.delete('1.0', '101.0')
        self.log.see('end')
        self.log.configure(state='disabled')

    def selected_game(self):
        if not self.game.get().strip():
            raise ValueError('Select the installed game directory.')
        game = Path(self.game.get()).expanduser().resolve()
        if not (game / 'BepInEx/core/BepInEx.dll').is_file():
            raise ValueError('BepInEx 5 was not found in this game directory.')
        return game

    def browse(self):
        directory = filedialog.askdirectory(initialdir=self.game.get() or str(Path.home()))
        if directory:
            self.game.set(directory)
            self.refresh()

    def refresh(self):
        if self.child is not None:
            return
        try:
            game = self.selected_game()
            self.start('status', [PYTHON, str(ROOT / 'tools/asset_database.py'), str(game), '--status'])
        except ValueError as exc:
            self.summary.set(str(exc))

    def set_busy(self, busy):
        for widget in (self.path_entry, self.browse_button, self.refresh_button, self.prepare_button, self.rebuild_button, self.play_button, self.viewer_button):
            widget.configure(state='disabled' if busy else 'normal')
        self.cancel_button.configure(state='normal' if busy and self.job != 'status' else 'disabled')

    def start(self, job, command):
        if self.child is not None:
            return
        try:
            child = subprocess.Popen(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, bufsize=1, start_new_session=True)
        except OSError as exc:
            self.state.set(str(exc))
            return
        self.child, self.job = child, job
        self.set_busy(True)
        self.state.set({'status':'Checking assets…', 'prepare':'Preparing assets…', 'session':'Renderer running'}[job])
        def read_output():
            with child.stdout:
                for line in child.stdout:
                    self.events.put(('line', line))
            self.events.put(('exit', child.wait()))
        threading.Thread(target=read_output, daemon=True).start()

    def prepare(self, force=False):
        try:
            game = self.selected_game()
            command = [PYTHON, '-u', str(ROOT / 'tools/asset_database.py'), str(game)]
            if force:
                command.append('--force')
            self.start('prepare', command)
        except ValueError as exc:
            messagebox.showerror('Al Dente', str(exc))

    def rebuild(self):
        if messagebox.askyesno('Rebuild cache', 'Re-decode every installed asset bundle? This may take a while.'):
            self.prepare(True)

    def play(self, start_game):
        try:
            game = self.selected_game()
            if not (ROOT / 'build/aldente').is_file():
                raise ValueError('Build Al Dente before starting a session.')
            if start_game:
                steam_command(game)  # Validate before launching the renderer.
            self.after_prepare = start_game
            # A quick incremental preparation also invalidates changed bundles.
            self.prepare()
        except ValueError as exc:
            messagebox.showerror('Al Dente', str(exc))

    def start_session(self, start_game):
        game = self.selected_game()
        self.start('session', launch_arguments(game, self.vsync.get(), self.mips.get(), self.skins.get()))
        if start_game and self.child is not None:
            # The URI handler can exit after the renderer starts. Wait off the Tk thread.
            threading.Thread(target=self.launch_steam, args=(game, self.child), daemon=True).start()

    def launch_steam(self, game, session_child):
        try:
            result = subprocess.run(steam_command(game), stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            if result.returncode == 0:
                return
            reason = f'Steam launcher exited with status {result.returncode}'
        except (OSError, ValueError) as exc:
            reason = str(exc)
        self.events.put(('steam_failure', (session_child, f'Steam launch failed: {reason}. Start the game manually.')))

    def cancel(self):
        self.after_prepare = None
        if self.child is not None and self.child.poll() is None:
            # Session's KeyboardInterrupt handler releases its lease and children.
            self.child.send_signal(signal.SIGINT)
            self.state.set('Stopping…')

    def close(self):
        self.closing = True
        if self.child is not None:
            self.cancel()
        else:
            self.root.destroy()

    def poll(self):
        for _ in range(150):
            try:
                kind, value = self.events.get_nowait()
            except queue.Empty:
                break
            if kind == 'line':
                self.append(value)
                match = re.match(r'\[(\d+)/(\d+)\]', value)
                if match and self.job == 'prepare':
                    self.progress.configure(maximum=int(match[2]), value=int(match[1])-1)
                if self.job == 'status':
                    try:
                        result = json.loads(value)
                        self.progress.configure(maximum=max(1, result['bundles']), value=result['ready'])
                        self.summary.set(f"{result['ready']} / {result['bundles']} bundles prepared · {result['meshes']:,} meshes · {result['bytes']/1048576:.0f} MiB on disk" + (f" · {result['failed_meshes']} mesh failures (fallback)" if result['failed_meshes'] else ''))
                    except (ValueError, KeyError, TypeError):
                        pass
            elif kind == 'steam_failure':
                session_child, message = value
                if session_child is self.child:
                    self.append(message)
                    self.state.set('Start Garfield Kart manually')
            else:
                job = self.job
                self.child = self.job = None
                self.set_busy(False)
                self.state.set('Ready' if value == 0 else f'{job.capitalize()} stopped (exit {value})')
                if self.closing:
                    self.root.destroy()
                    return
                if job == 'prepare':
                    if value == 0:
                        self.progress.configure(value=self.progress.cget('maximum'))
                        self.summary.set('Asset preparation complete. Ready to play.')
                    requested = self.after_prepare
                    self.after_prepare = None
                    if requested is not None and (value == 0 or (value == 1 and messagebox.askyesno('Partial cache', 'Some assets could not be prepared. Start anyway with fallback scanning?'))):
                        self.start_session(requested)
                    else:
                        self.refresh()
                elif job == 'session':
                    self.refresh()
        self.root.after(100, self.poll)


def main():
    root = tk.Tk()
    Launcher(root)
    root.mainloop()


if __name__ == '__main__':
    main()
