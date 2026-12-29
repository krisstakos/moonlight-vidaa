#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Shows the real menu page in a desktop browser with made-up games and no TV or PC.

python3 docs/demo/demo.py, then open http://127.0.0.1:8899/?scene=library (or settings, waking)."""
import html
import sys
import urllib.parse
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

WEB = Path(__file__).resolve().parents[2] / 'web'
# Invented titles: name, two colours, and a shape drawn on the cover.
GAMES = [('Desktop', '#24506e', '#0e1d2b', 'screen'), ('Steam Big Picture', '#1b3a5c', '#0a1420', 'pad'),
         ('Neon Circuit', '#ff3d81', '#2b1055', 'road'), ('Skyreach', '#8fd3f4', '#3a6073', 'peak'),
         ('Last Lantern', '#f7971e', '#3b1c0a', 'moon'), ('Orbit Nine', '#5f2c82', '#0b1026', 'ring'),
         ('Moss and Stone', '#7bb661', '#1c3a21', 'peak'), ('Iron Harbor', '#9aa5b1', '#27323d', 'wave'),
         ('Paper Kingdom', '#f6d365', '#c0553a', 'peak'), ('Dust Runner', '#d9a066', '#5b2e1a', 'road')]
SHAPES = {
    'screen': '<rect x="110" y="250" width="380" height="240" rx="18" fill="none" stroke="#fff" stroke-width="16"/><path d="M230 550h140" stroke="#fff" stroke-width="16"/>',
    'pad': '<rect x="120" y="290" width="360" height="190" rx="95" fill="#fff"/><path d="M215 340v90M170 385h90" stroke="#1b3a5c" stroke-width="22"/><circle cx="370" cy="360" r="18" fill="#1b3a5c"/><circle cx="410" cy="405" r="18" fill="#1b3a5c"/>',
    'road': '<circle cx="300" cy="300" r="120" fill="#fff" opacity=".85"/><path d="M250 420h100l190 380H60z" fill="#000" opacity=".45"/><path d="M300 450v45M300 530v60" stroke="#fff" stroke-width="12"/>',
    'peak': '<circle cx="420" cy="220" r="60" fill="#fff" opacity=".9"/><path d="M0 640 210 300l120 190 90-120 180 270v160H0z" fill="#000" opacity=".4"/><path d="m210 300 60 96-55 30-50-46z" fill="#fff" opacity=".9"/>',
    'moon': '<circle cx="300" cy="330" r="130" fill="#fff" opacity=".9"/><circle cx="355" cy="295" r="115" fill="#a35a12"/><path d="M0 620q150-70 300 0t300 0v180H0z" fill="#000" opacity=".45"/>',
    'ring': '<circle cx="300" cy="360" r="110" fill="#fff" opacity=".9"/><ellipse cx="300" cy="360" rx="230" ry="60" fill="none" stroke="#fff" stroke-width="16" transform="rotate(-20 300 360)"/>',
    'wave': '<path d="M300 180v260M220 440h160l-30 70H250z" stroke="#fff" stroke-width="16" fill="#fff"/><path d="M0 570q75-60 150 0t150 0 150 0 150 0v230H0z" fill="#000" opacity=".4"/>'}
MOCK = '''<script>
const scene = new URLSearchParams(location.search).get('scene') || 'library';
localStorage.setItem('pc', '192.168.1.10');
localStorage.setItem('moonlightSettings', JSON.stringify({height:2160, fps:60, bitrate:80000}));
Object.defineProperty(navigator, 'getGamepads', {value: () => [{connected:true, mapping:'standard', id:'Demo pad', axes:[0,0,0,0], buttons:[]}]});
window.WebSocket = class {
  constructor() { this.readyState = 1; setTimeout(() => this.onopen(), 0); }
  close() {}
  say(m) { setTimeout(() => this.onmessage({data: JSON.stringify(m)}), 0); }
  send(text) {
    const m = JSON.parse(text);
    if (m.t === 'discover') this.say({event:'pcs', pcs: scene === 'waking' ? [] : [{name:'GAMING-PC', host:'192.168.1.10'}]});
    if (m.t === 'apps' && scene === 'waking') this.say({event:'waking'});
    if (m.t === 'apps' && scene !== 'waking') { this.say({event:'apps', host:m.host, apps:GAMES});
      if (scene === 'settings') setTimeout(() => settingsOpen.click(), 50); }
    if (m.t === 'start') this.say({event:'stopped', reason:'This is a demo without a PC.'});
    if (m.t === 'stop') this.say({event:'stopped', reason:'Stopped'});
  }
};
</script>'''


class Demo(BaseHTTPRequestHandler):
    def do_GET(self):
        url = urllib.parse.urlparse(self.path)
        query = urllib.parse.parse_qs(url.query)
        if url.path == '/artwork':
            name, a, b, shape = GAMES[int(query['id'][0]) % len(GAMES)]
            words = name.split()
            title = ''.join(f'<text x="300" y="{690 + 58 * i - 29 * (len(words) > 2)}">{html.escape(w)}</text>'
                            for i, w in enumerate([' '.join(words[:-1]), words[-1]] if len(words) > 1 else words))
            body, kind = (f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 600 800"><defs><linearGradient id="g" x2=".6" y2="1">'
                          f'<stop stop-color="{a}"/><stop offset="1" stop-color="{b}"/></linearGradient></defs><rect width="600" height="800" fill="url(#g)"/>'
                          f'{SHAPES[shape]}<g fill="#fff" font-family="Arial,sans-serif" font-size="54" font-weight="bold" text-anchor="middle">{title}</g></svg>').encode(), 'image/svg+xml'
        elif url.path in ('/', '/moonlight-rtc.js', '/moonlight.svg'):
            body = (WEB / ('moonlight.html' if url.path == '/' else url.path[1:])).read_bytes()
            kind = {'/': 'text/html; charset=utf-8', '/moonlight-rtc.js': 'text/javascript', '/moonlight.svg': 'image/svg+xml'}[url.path]
            if url.path == '/':
                games = str([{'id': i, 'name': g[0]} for i, g in enumerate(GAMES)])
                body = body.replace(b'<script src="/moonlight-rtc.js">', MOCK.replace('GAMES', games).encode() + b'\n<script src="/moonlight-rtc.js">', 1)
        else:
            return self.send_error(404)
        self.send_response(200)
        self.send_header('Content-Type', kind)
        self.send_header('Content-Length', str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def log_message(self, *args):
        pass


if __name__ == '__main__':
    ThreadingHTTPServer(('127.0.0.1', int(sys.argv[1]) if len(sys.argv) > 1 else 8899), Demo).serve_forever()
