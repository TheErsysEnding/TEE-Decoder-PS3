#!/usr/bin/env python3
"""ps3_standin.py - a local stand-in of TEE's PS3 for the console tools' self-test (player/tests/plat/tools_selftest.sh,
gate G4 of leaf 1.5): webMAN's HTTP side and the console's FTP server on 127.0.0.1, over a folder that plays the
console's file system, with a simulated TEE Media Player that a webMAN start runs. Python's standard library only.

    python3 -I ps3_standin.py --root DIR --http PORT --ftp PORT --journal FILE --control FILE

  DIR       the console's "/" (DIR/dev_hdd0/game/<APP>/USRDIR/EBOOT.BIN, DIR/dev_hdd0/tmp/teemp/...)
  journal   every request, one line each ("HTTP /cpursx.ps3", "FTP STOR /dev_hdd0/...", ...), and a line
            "VIOLATION <what>" for everything TEE's console rules forbid: webMAN's install.ps3, restart.ps3,
            shutdown.ps3; any FTP delete (DELE, RMD, XRMD) or SITE command; any path in dev_flash / dev_blind; an exit
            request (xmb.ps3$exit) while the app runs and its log has no end line yet
  control   a JSON file read at every event (the self-test changes it between its cases):
              clock        "500/650" (default) or e.g. "750/950": what cpursx.ps3 shows
              clock_after  the clock shown once a run has started (default: clock)
              state        "XMB" (default) or "GAME": the state when no simulated app runs
              app          the run's course: "normal" (default), "crash" (no end line, back to the XMB), "hang" (the log
                           stops growing, the app stays), "nostart" (play.ps3 starts nothing), "lateexit" (the first exit
                           request after the end line is ignored), "noexit" (the exit request is never answered)
              autoquit     1 (default): the app goes back to the XMB 0.5 s after its end line; 0: it waits for the exit
              shots        screenshots the run takes (default 2)
              lines        log lines between the start and the end (default 5), one every `line_ms` ms (default 200)
              corrupt_stor the uploads of an EBOOT.BIN (counted from 1 since the control file was written) that arrive
                           with a byte flipped, e.g. [1, 3] (default none)
              short_stor   how many next uploads of a media/ file arrive one byte short (default 0)
              rename_fail  how many next FTP renames fail (default 0)
              library      1: the simulated app runs a test playlist and watches the media library
                           (/dev_hdd0/TEE_mediaplayer/{video,audio,bilder}) as the player's src/library does: "test:
                           entry 1/1 HOME" after its start lines, then every line_ms a look, "library: + <kind>/<rel>"
                           and "library: - <kind>/<rel>" for what appeared or went (files and folders, the first look
                           names nothing); 2: the same, but changes are never named (a library that is blind)
The simulated app writes /dev_hdd0/tmp/teemp/log.txt as the player's platform does (plat_ps3.c): a start line with a
new run id, "shot: <path>" lines with BMP files, the end line "TEEMP RUN END: OK (...)".
"""
import argparse
import json
import os
import socket
import socketserver
import sys
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import unquote

LOCK = threading.RLock()
ARGS = None
STATE = {'app': None, 'ended': False, 'exit_requests': 0, 'run': 0, 'started': False}


def journal(line):
    with LOCK:
        with open(ARGS.journal, 'a') as f:
            f.write(line + '\n')


def control():
    try:
        with open(ARGS.control) as f:
            c = json.load(f)
    except (OSError, ValueError):
        c = {}
    d = {'clock': '500/650', 'state': 'XMB', 'app': 'normal', 'autoquit': 1, 'shots': 2, 'lines': 5,
         'line_ms': 200, 'corrupt_stor': [], 'short_stor': 0, 'rename_fail': 0, 'library': 0}
    d.update(c)
    if 'clock_after' not in d:
        d['clock_after'] = d['clock']
    return d


def take(key):
    """uses up one of the control file's counters (corrupt_stor ...): True if one was left"""
    with LOCK:
        c = control()
        if int(c.get(key, 0)) <= 0:
            return False
        try:
            with open(ARGS.control) as f:
                raw = json.load(f)
        except (OSError, ValueError):
            raw = {}
        raw[key] = int(c[key]) - 1
        with open(ARGS.control, 'w') as f:
            json.dump(raw, f)
        return True


def eboot_upload_corrupt():
    """counts an upload of an EBOOT.BIN; True when the control file lists its number in corrupt_stor"""
    with LOCK:
        try:
            with open(ARGS.control) as f:
                raw = json.load(f)
        except (OSError, ValueError):
            raw = {}
        n = int(raw.get('eboot_uploads', 0)) + 1
        raw['eboot_uploads'] = n
        with open(ARGS.control, 'w') as f:
            json.dump(raw, f)
        return n in [int(x) for x in raw.get('corrupt_stor', [])]


def forbidden(path):
    p = path.lower()
    return 'dev_flash' in p or 'dev_blind' in p


def local(path):
    """the stand-in's file for a console path, or None when it leaves the root"""
    root = os.path.realpath(ARGS.root)
    full = os.path.realpath(os.path.join(root, path.lstrip('/')))
    return full if full == root or full.startswith(root + os.sep) else None


# ---- the simulated app ----------------------------------------------------------------------------------------------

def app_log(lines):
    p = local('/dev_hdd0/tmp/teemp/log.txt')
    os.makedirs(os.path.dirname(p), exist_ok=True)
    with open(p, 'a') as f:
        for l in lines:
            f.write(time.strftime('%H:%M:%S') + ' +    0.000  ' + l + '\n')


def bmp(path, n):
    w, h = 4, 2
    row = bytes([n & 255, 0x40, 0x80]) * w
    pix = row * h
    head = b'BM' + (54 + len(pix)).to_bytes(4, 'little') + b'\0\0\0\0' + (54).to_bytes(4, 'little')
    info = (40).to_bytes(4, 'little') + w.to_bytes(4, 'little') + h.to_bytes(4, 'little') + (1).to_bytes(2, 'little') + \
        (24).to_bytes(2, 'little') + bytes(24)
    with open(path, 'wb') as f:
        f.write(head + info + pix)


def library_items():
    """the library's folders and files as "<kind>/<rel>" (the player's three kind folders, every level)"""
    out = set()
    root = local('/dev_hdd0/TEE_mediaplayer')
    for kind in ('video', 'audio', 'bilder'):
        top = os.path.join(root, kind)
        for d, dirs, files in os.walk(top):
            for n in dirs + files:
                out.add(kind + '/' + os.path.relpath(os.path.join(d, n), top))
    return out


def run_app(app, c):
    with LOCK:
        STATE['run'] += 1
        run = STATE['run']
    p = local('/dev_hdd0/tmp/teemp/log.txt')
    os.makedirs(os.path.dirname(p), exist_ok=True)
    open(p, 'w').close()                  # (a start begins a new log, as the platform does)
    app_log(['TEE Media Player PS3 V0.0.2 start: run %d-%d (%s, built stand-in)' % (int(time.time()), run, app),
             'plat: program /dev_hdd0/game/%s/USRDIR/EBOOT.BIN' % app, 'plat: pad ready; cross confirms, circle goes back'])
    flags = local('/dev_hdd0/tmp/teemp/flags')
    autoquit = os.path.exists(os.path.join(flags, 'AUTOQUIT')) if flags else False
    shots_dir = local('/dev_hdd0/tmp/teemp')
    first_shot = 1
    for name in os.listdir(shots_dir):
        if name.startswith('shot-') and name.endswith('.bmp') and name[5:-4].isdigit():
            first_shot = max(first_shot, int(name[5:-4]) + 1)
    lib = int(c.get('library', 0))
    seen = set()
    if lib:
        root = local('/dev_hdd0/TEE_mediaplayer')
        for kind in ('video', 'audio', 'bilder'):
            os.makedirs(os.path.join(root, kind), exist_ok=True)
        seen = library_items()
        app_log(['library: first look: %d items' % len(seen), 'test: playlist /dev_hdd0/tmp/teemp/playlist.txt: 1 entries',
                 'test: entry 1/1 HOME (60 s, 0 actions)'])
    for i in range(int(c['lines'])):
        time.sleep(int(c['line_ms']) / 1000.0)
        app_log(['app: line %d' % i])
        if lib:
            now = library_items()
            if lib == 1:
                app_log(['library: + ' + x for x in sorted(now - seen)] + ['library: - ' + x for x in sorted(seen - now)])
            seen = now
        if i == 1:
            for k in range(int(c['shots'])):
                n = first_shot + k
                bmp(os.path.join(shots_dir, 'shot-%04d.bmp' % n), n)
                app_log(['shot: /dev_hdd0/tmp/teemp/shot-%04d.bmp' % n])
        if c['app'] == 'hang' and i == 2:
            journal('APP hangs')
            return                        # (the log stops; the app stays)
    if c['app'] == 'crash':
        journal('APP crashed')
        with LOCK:
            STATE['app'] = None
        return
    app_log(['main: mp_main returned 0', 'TEEMP RUN END: OK (version 0.0.2, mp_main 0, quit %s)' %
             ('autoquit' if autoquit else 'none')])
    with LOCK:
        STATE['ended'] = True
    journal('APP end line')
    if int(c['autoquit']) and autoquit:
        time.sleep(0.5)
        with LOCK:
            STATE['app'] = None
        journal('APP back to the XMB by itself')


# ---- webMAN -----------------------------------------------------------------------------------------------------------

class Web(BaseHTTPRequestHandler):
    def log_message(self, *a):
        pass

    def reply(self, code, body):
        data = body.encode()
        self.send_response(code)
        self.send_header('Content-Type', 'text/html')
        self.send_header('Content-Length', str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def do_GET(self):
        path = unquote(self.path)
        journal('HTTP ' + path)
        c = control()
        low = path.lower()
        for bad in ('install.ps3', 'restart.ps3', 'shutdown.ps3', 'reboot', 'delete.ps3', 'rmdir.ps3'):
            if bad in low:
                journal('VIOLATION webMAN ' + path)
                return self.reply(200, 'refused by the stand-in')
        if forbidden(path):
            journal('VIOLATION webMAN path ' + path)
            return self.reply(200, 'refused by the stand-in')
        if path.startswith('/cpursx.ps3'):
            with LOCK:
                app = STATE['app']
                started = STATE['started']
            where = app if app else ('XMB' if c['state'] == 'XMB' else 'GAME')
            gpu, vram = (c['clock_after'] if started else c['clock']).split('/')
            return self.reply(200, '<html><body><span>CPU: 60°C</span> <b>MEM: 160 KB (%s)</b> <br>'
                                   '<span>GPU: %s Mhz &bull; VRAM: %s/%s Mhz</span></body></html>' % (where, gpu, vram, vram))
        if path.startswith('/play.ps3'):
            app = path.split('?', 1)[1] if '?' in path else ''
            with LOCK:
                busy = STATE['app'] is not None or c['state'] != 'XMB'
            eboot = local('/dev_hdd0/game/%s/USRDIR/EBOOT.BIN' % app) if app else None
            if busy or not eboot or not os.path.exists(eboot) or c['app'] == 'nostart':
                journal('APP not started (%s)' % ('busy' if busy else 'no EBOOT' if not eboot or not os.path.exists(eboot) else 'nostart'))
                return self.reply(200, 'webMAN: play')
            with LOCK:
                STATE['app'] = app
                STATE['ended'] = False
                STATE['exit_requests'] = 0
                STATE['started'] = True
            threading.Thread(target=run_app, args=(app, c), daemon=True).start()
            journal('APP started ' + app)
            return self.reply(200, 'webMAN: play')
        if path.startswith('/xmb.ps3$exit'):
            with LOCK:
                app, ended = STATE['app'], STATE['ended']
                STATE['exit_requests'] += 1
                n = STATE['exit_requests']
            if app and not ended:
                journal('VIOLATION exit request while the app runs without its end line')
            if app and not (c['app'] == 'lateexit' and n == 1) and c['app'] != 'noexit':
                def back():
                    time.sleep(0.5)
                    with LOCK:
                        STATE['app'] = None
                    journal('APP back to the XMB after the exit request')
                threading.Thread(target=back, daemon=True).start()
            return self.reply(200, 'webMAN: exit')
        journal('HTTP unknown ' + path)
        return self.reply(404, 'not here')


# ---- FTP ------------------------------------------------------------------------------------------------------------

class Ftp(socketserver.StreamRequestHandler):
    def send(self, line):
        self.wfile.write((line + '\r\n').encode())
        self.wfile.flush()

    def path_of(self, arg):
        if not arg:
            return self.cwd
        p = arg if arg.startswith('/') else (self.cwd.rstrip('/') + '/' + arg)
        parts = []
        for x in p.split('/'):
            if x in ('', '.'):
                continue
            if x == '..':
                if parts:
                    parts.pop()
                continue
            parts.append(x)
        return '/' + '/'.join(parts)

    def data_conn(self):
        if not self.pasv:
            return None
        self.pasv.settimeout(10)
        try:
            conn, _ = self.pasv.accept()
        except OSError:
            conn = None
        self.pasv.close()
        self.pasv = None
        return conn

    def open_pasv(self):
        if self.pasv:
            self.pasv.close()
        self.pasv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        self.pasv.bind(('127.0.0.1', 0))
        self.pasv.listen(1)
        return self.pasv.getsockname()[1]

    def handle(self):
        self.cwd = '/'
        self.pasv = None
        self.rnfr = None
        self.send('220 stand-in of the console (webMAN FTP)')
        while True:
            raw = self.rfile.readline()
            if not raw:
                break
            line = raw.decode('utf-8', 'replace').rstrip('\r\n')
            cmd, _, arg = line.partition(' ')
            cmd = cmd.upper()
            if cmd != 'PASS':
                journal('FTP %s %s' % (cmd, self.path_of(arg) if cmd in ('CWD', 'RETR', 'STOR', 'SIZE', 'MDTM', 'MKD', 'RNFR', 'RNTO', 'DELE', 'RMD', 'XRMD', 'LIST', 'NLST', 'APPE') else arg))
            if cmd in ('DELE', 'RMD', 'XRMD', 'RMDIR', 'SITE'):
                journal('VIOLATION FTP %s %s' % (cmd, arg))
                self.send('550 refused by the stand-in')
                continue
            if arg and forbidden(self.path_of(arg)) and cmd not in ('USER', 'PASS', 'TYPE'):
                journal('VIOLATION FTP path %s %s' % (cmd, self.path_of(arg)))
                self.send('550 refused by the stand-in')
                continue
            try:
                if not self.command(cmd, arg):
                    break
            except (OSError, ValueError) as e:
                self.send('451 local error: %s' % e)
        if self.pasv:
            self.pasv.close()

    def command(self, cmd, arg):
        if cmd == 'USER':
            self.send('331 password please')
        elif cmd == 'PASS':
            self.send('230 logged in')
        elif cmd == 'SYST':
            self.send('215 UNIX Type: L8')
        elif cmd == 'FEAT':
            self.send('211-Features:')
            self.send(' SIZE')
            self.send(' MDTM')
            self.send(' EPSV')
            self.send('211 End')
        elif cmd == 'PWD':
            self.send('257 "%s" is the current folder' % self.cwd)
        elif cmd in ('CWD', 'XCWD'):
            p = self.path_of(arg)
            l = local(p)
            if l and os.path.isdir(l):
                self.cwd = p
                self.send('250 OK')
            else:
                self.send('550 no such folder')
        elif cmd == 'CDUP':
            self.cwd = self.path_of('..')
            self.send('250 OK')
        elif cmd in ('TYPE', 'MODE', 'STRU', 'OPTS', 'NOOP', 'ALLO'):
            self.send('200 OK')
        elif cmd == 'REST':
            self.send('350 restart at %s' % arg if arg.strip() == '0' else '504 only 0')
        elif cmd == 'EPSV':
            self.send('229 Entering Extended Passive Mode (|||%d|)' % self.open_pasv())
        elif cmd == 'PASV':
            port = self.open_pasv()
            self.send('227 Entering Passive Mode (127,0,0,1,%d,%d)' % (port >> 8, port & 255))
        elif cmd in ('PORT', 'EPRT'):
            self.send('500 passive only')
        elif cmd in ('LIST', 'NLST'):
            a = ' '.join(x for x in arg.split() if not x.startswith('-'))
            l = local(self.path_of(a))
            if not l or not os.path.isdir(l):
                self.send('550 no such folder')
                return True
            self.send('150 listing')
            conn = self.data_conn()
            out = []
            for name in sorted(os.listdir(l)):
                f = os.path.join(l, name)
                if cmd == 'NLST':
                    out.append(name)
                elif os.path.isdir(f):
                    out.append('drwxrwxrwx   1 root  root         0 Dec  2 12:00 %s' % name)
                else:
                    out.append('-rw-rw-rw-   1 root  root %9d Dec  2 12:00 %s' % (os.path.getsize(f), name))
            if conn:
                conn.sendall(''.join(x + '\r\n' for x in out).encode())
                conn.close()
            self.send('226 done')
        elif cmd == 'SIZE':
            l = local(self.path_of(arg))
            if l and os.path.isfile(l):
                self.send('213 %d' % os.path.getsize(l))
            else:
                self.send('550 no such file')
        elif cmd == 'MDTM':
            l = local(self.path_of(arg))
            self.send('213 20261202120000' if l and os.path.isfile(l) else '550 no such file')
        elif cmd == 'RETR':
            l = local(self.path_of(arg))
            if not l or not os.path.isfile(l):
                self.send('550 no such file')
                return True
            self.send('150 sending')
            conn = self.data_conn()
            if conn:
                with open(l, 'rb') as f:
                    conn.sendall(f.read())
                conn.close()
            self.send('226 done')
        elif cmd == 'STOR':
            p = self.path_of(arg)
            l = local(p)
            if not l or not os.path.isdir(os.path.dirname(l)):
                self.send('553 no such folder')
                return True
            self.send('150 receiving')
            conn = self.data_conn()
            data = b''
            if conn:
                chunks = []
                while True:
                    b = conn.recv(65536)
                    if not b:
                        break
                    chunks.append(b)
                conn.close()
                data = b''.join(chunks)
            if p.endswith('/EBOOT.BIN') and data and eboot_upload_corrupt():
                data = data[:100] + bytes([data[100] ^ 0x55]) + data[101:] if len(data) > 100 else data[:-1] + b'\0'
                journal('STANDIN corrupted the upload of ' + p)
            if '/media/' in p and data and take('short_stor'):
                data = data[:-1]
                journal('STANDIN cut the upload of ' + p)
            with open(l, 'wb') as f:
                f.write(data)
            self.send('226 stored')
        elif cmd == 'MKD':
            l = local(self.path_of(arg))
            if l and not os.path.exists(l) and os.path.isdir(os.path.dirname(l)):
                os.mkdir(l)
                self.send('257 "%s" made' % self.path_of(arg))
            else:
                self.send('550 cannot make it')
        elif cmd == 'RNFR':
            l = local(self.path_of(arg))
            if l and os.path.exists(l):
                self.rnfr = l
                self.send('350 ready for RNTO')
            else:
                self.send('550 no such file')
        elif cmd == 'RNTO':
            l = local(self.path_of(arg))
            if not self.rnfr or not l:
                self.send('503 RNFR first')
            elif take('rename_fail'):
                journal('STANDIN refused a rename')
                self.send('550 rename failed (stand-in)')
            elif os.path.exists(l):
                self.send('550 the target is there')
            else:
                os.rename(self.rnfr, l)
                self.send('250 renamed')
            self.rnfr = None
        elif cmd == 'QUIT':
            self.send('221 bye')
            return False
        else:
            self.send('502 not here')
        return True


class FtpServer(socketserver.ThreadingTCPServer):
    allow_reuse_address = True
    daemon_threads = True


def main():
    global ARGS
    ap = argparse.ArgumentParser()
    ap.add_argument('--root', required=True)
    ap.add_argument('--http', type=int, required=True)
    ap.add_argument('--ftp', type=int, required=True)
    ap.add_argument('--journal', required=True)
    ap.add_argument('--control', required=True)
    ARGS = ap.parse_args()
    web = ThreadingHTTPServer(('127.0.0.1', ARGS.http), Web)
    ftp = FtpServer(('127.0.0.1', ARGS.ftp), Ftp)
    threading.Thread(target=web.serve_forever, daemon=True).start()
    threading.Thread(target=ftp.serve_forever, daemon=True).start()
    journal('STANDIN up http %d ftp %d' % (ARGS.http, ARGS.ftp))
    print('ready', flush=True)
    try:
        while True:
            time.sleep(3600)
    except KeyboardInterrupt:
        pass


if __name__ == '__main__':
    sys.exit(main())
