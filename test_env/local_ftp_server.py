#!/usr/bin/env python3
"""
Lightweight, zero-dependency local FTP server for testing musync multi-device FTP sync.

Default usage (starts two simulated devices simultaneously):
    python test_env/local_ftp_server.py
      - Device 1: 127.0.0.1:2121 -> test_env/devices/device1
      - Device 2: 127.0.0.1:2122 -> test_env/devices/device2

Custom single-device usage:
    python test_env/local_ftp_server.py --port 2121 --root test_env/devices/device1 [--user test --password secret]
"""

import argparse
import datetime
import os
import pathlib
import posixpath
import socket
import socketserver
import stat
import threading


class FtpSessionHandler(socketserver.StreamRequestHandler):
    def setup(self):
        super().setup()
        self.root_dir = pathlib.Path(self.server.root_dir).resolve()
        self.root_dir.mkdir(parents=True, exist_ok=True)
        self.cwd = "/"
        self.authenticated = False
        self.pending_user = None
        self.pasv_sock = None
        self.transfer_type = "I"

    def finish(self):
        self._close_pasv()
        super().finish()

    def _close_pasv(self):
        if self.pasv_sock is not None:
            try:
                self.pasv_sock.close()
            except OSError:
                pass
            self.pasv_sock = None

    def _send(self, line: str):
        self.wfile.write((line + "\r\n").encode("utf-8"))
        self.wfile.flush()

    def _resolve_path(self, arg: str) -> tuple[str, pathlib.Path]:
        if not arg:
            virtual = self.cwd
        else:
            arg = arg.replace("\\", "/")
            if arg.startswith("/"):
                virtual = posixpath.normpath(arg)
            else:
                virtual = posixpath.normpath(posixpath.join(self.cwd, arg))
        if not virtual.startswith("/"):
            virtual = "/" + virtual

        rel = virtual.lstrip("/")
        real = (self.root_dir / rel).resolve()
        # Prevent directory traversal outside root_dir
        try:
            real.relative_to(self.root_dir)
        except ValueError:
            return "/", self.root_dir
        return virtual, real

    def _accept_data(self) -> socket.socket | None:
        if self.pasv_sock is None:
            self._send("425 Use PASV or EPSV first.")
            return None
        try:
            self.pasv_sock.settimeout(15.0)
            conn, _ = self.pasv_sock.accept()
            conn.settimeout(15.0)
            return conn
        except OSError as exc:
            self._send(f"425 Cannot open data connection: {exc}")
            return None
        finally:
            self._close_pasv()

    def handle(self):
        self._send(f"220 musync local test FTP server ({self.server.label}) ready.")
        while True:
            raw = self.rfile.readline()
            if not raw:
                break
            try:
                line = raw.decode("utf-8", errors="replace").strip("\r\n")
            except Exception:
                break
            if not line:
                continue

            parts = line.split(" ", 1)
            cmd = parts[0].upper()
            arg = parts[1] if len(parts) > 1 else ""

            if cmd == "QUIT":
                self._send("221 Goodbye.")
                break
            elif cmd == "USER":
                self.pending_user = arg
                if self.server.username is None:
                    self.authenticated = True
                    self._send("230 Anonymous login ok.")
                else:
                    self._send("331 Password required.")
            elif cmd == "PASS":
                if self.server.username is None or (
                    self.pending_user == self.server.username and arg == self.server.password
                ):
                    self.authenticated = True
                    self._send("230 Login successful.")
                else:
                    self.authenticated = False
                    self._send("530 Login incorrect.")
            elif cmd == "SYST":
                self._send("215 UNIX Type: L8")
            elif cmd == "FEAT":
                self._send("211-Features:\r\n UTF8\r\n MLSD\r\n SIZE\r\n PASV\r\n EPSV\r\n211 End")
            elif cmd == "OPTS":
                self._send("200 OK.")
            elif cmd == "NOOP":
                self._send("200 NOOP ok.")
            elif not self.authenticated:
                self._send("530 Please login with USER and PASS.")
            elif cmd == "TYPE":
                self.transfer_type = arg.upper() or "I"
                self._send(f"200 Switching to {self.transfer_type} mode.")
            elif cmd == "PWD" or cmd == "XPWD":
                self._send(f'257 "{self.cwd}" is the current directory.')
            elif cmd == "CWD":
                vpath, rpath = self._resolve_path(arg)
                if rpath.is_dir():
                    self.cwd = vpath
                    self._send(f'250 Directory changed to "{self.cwd}".')
                else:
                    self._send("550 Failed to change directory.")
            elif cmd == "CDUP":
                vpath, rpath = self._resolve_path("..")
                if rpath.is_dir():
                    self.cwd = vpath
                self._send("250 Directory successfully changed.")
            elif cmd == "MKD" or cmd == "XMKD":
                vpath, rpath = self._resolve_path(arg)
                try:
                    rpath.mkdir(parents=False, exist_ok=False)
                    self._send(f'257 "{vpath}" created.')
                except FileExistsError:
                    self._send("550 Directory already exists.")
                except OSError as exc:
                    self._send(f"550 Create directory failed: {exc}")
            elif cmd == "RMD" or cmd == "XRMD":
                _, rpath = self._resolve_path(arg)
                if rpath == self.root_dir:
                    self._send("550 Cannot remove root directory.")
                else:
                    try:
                        rpath.rmdir()
                        self._send("250 Directory removed.")
                    except OSError as exc:
                        self._send(f"550 Remove directory failed: {exc}")
            elif cmd == "DELE":
                _, rpath = self._resolve_path(arg)
                try:
                    if rpath.is_file():
                        rpath.unlink()
                        self._send("250 File deleted.")
                    else:
                        self._send("550 File not found.")
                except OSError as exc:
                    self._send(f"550 Delete failed: {exc}")
            elif cmd == "SIZE":
                _, rpath = self._resolve_path(arg)
                if rpath.is_file():
                    self._send(f"213 {rpath.stat().st_size}")
                else:
                    self._send("550 Could not get file size.")
            elif cmd == "PASV":
                self._close_pasv()
                sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
                sock.bind((self.server.bind_host, 0))
                sock.listen(1)
                self.pasv_sock = sock
                ip = self.server.bind_host
                if ip == "0.0.0.0":
                    ip = "127.0.0.1"
                port = sock.getsockname()[1]
                h = ip.replace(".", ",")
                self._send(f"227 Entering Passive Mode ({h},{port // 256},{port % 256}).")
            elif cmd == "EPSV":
                self._close_pasv()
                sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
                sock.bind((self.server.bind_host, 0))
                sock.listen(1)
                self.pasv_sock = sock
                port = sock.getsockname()[1]
                self._send(f"229 Entering Extended Passive Mode (|||{port}|).")
            elif cmd == "MLSD":
                _, rpath = self._resolve_path(arg)
                if not rpath.is_dir():
                    self._close_pasv()
                    self._send("550 Directory not found.")
                    continue
                self._send("150 Opening data connection for MLSD.")
                conn = self._accept_data()
                if conn is None:
                    continue
                try:
                    lines = []
                    for entry in sorted(rpath.iterdir(), key=lambda p: p.name.lower()):
                        st = entry.stat()
                        mtime = datetime.datetime.fromtimestamp(
                            st.st_mtime, datetime.timezone.utc
                        ).strftime("%Y%m%d%H%M%S")
                        if entry.is_dir():
                            lines.append(f"type=dir;modify={mtime}; {entry.name}\r\n")
                        else:
                            lines.append(f"type=file;size={st.st_size};modify={mtime}; {entry.name}\r\n")
                    conn.sendall("".join(lines).encode("utf-8"))
                finally:
                    conn.close()
                self._send("226 Transfer complete.")
            elif cmd == "LIST":
                _, rpath = self._resolve_path(arg)
                if not rpath.is_dir():
                    self._close_pasv()
                    self._send("550 Directory not found.")
                    continue
                self._send("150 Opening data connection for LIST.")
                conn = self._accept_data()
                if conn is None:
                    continue
                try:
                    lines = []
                    for entry in sorted(rpath.iterdir(), key=lambda p: p.name.lower()):
                        st = entry.stat()
                        perms = "drwxr-xr-x" if entry.is_dir() else "-rw-r--r--"
                        dt = datetime.datetime.fromtimestamp(st.st_mtime).strftime("%b %d %H:%M")
                        lines.append(f"{perms} 1 user group {st.st_size:>10} {dt} {entry.name}\r\n")
                    conn.sendall("".join(lines).encode("utf-8"))
                finally:
                    conn.close()
                self._send("226 Transfer complete.")
            elif cmd == "NLST":
                _, rpath = self._resolve_path(arg)
                if not rpath.is_dir():
                    self._close_pasv()
                    self._send("550 Directory not found.")
                    continue
                self._send("150 Opening data connection for NLST.")
                conn = self._accept_data()
                if conn is None:
                    continue
                try:
                    names = [e.name + "\r\n" for e in sorted(rpath.iterdir(), key=lambda p: p.name.lower())]
                    conn.sendall("".join(names).encode("utf-8"))
                finally:
                    conn.close()
                self._send("226 Transfer complete.")
            elif cmd == "STOR":
                _, rpath = self._resolve_path(arg)
                if not rpath.parent.is_dir():
                    self._close_pasv()
                    self._send("550 Parent directory does not exist.")
                    continue
                self._send("150 Ready to receive file.")
                conn = self._accept_data()
                if conn is None:
                    continue
                try:
                    with open(rpath, "wb") as f:
                        while True:
                            chunk = conn.recv(65536)
                            if not chunk:
                                break
                            f.write(chunk)
                    self._send("226 Transfer complete.")
                except OSError as exc:
                    self._send(f"451 Write error: {exc}")
                finally:
                    conn.close()
            elif cmd == "RETR":
                _, rpath = self._resolve_path(arg)
                if not rpath.is_file():
                    self._close_pasv()
                    self._send("550 File not found.")
                    continue
                self._send("150 Opening data connection for RETR.")
                conn = self._accept_data()
                if conn is None:
                    continue
                try:
                    with open(rpath, "rb") as f:
                        while True:
                            chunk = f.read(65536)
                            if not chunk:
                                break
                            conn.sendall(chunk)
                    self._send("226 Transfer complete.")
                except OSError as exc:
                    self._send(f"426 Transfer aborted: {exc}")
                finally:
                    conn.close()
            else:
                self._send(f"502 Command {cmd} not implemented.")


class LocalFtpServer(socketserver.ThreadingTCPServer):
    allow_reuse_address = True
    daemon_threads = True

    def __init__(self, bind_host: str, port: int, root_dir: str, label: str,
                 username: str | None = None, password: str | None = None):
        self.bind_host = bind_host
        self.root_dir = root_dir
        self.label = label
        self.username = username
        self.password = password
        super().__init__((bind_host, port), FtpSessionHandler)


def main():
    parser = argparse.ArgumentParser(description="Local FTP server(s) for testing musync")
    parser.add_argument("--host", default="127.0.0.1", help="Bind IP (default: 127.0.0.1)")
    parser.add_argument("--port", type=int, default=0, help="Single-server port (0 = run 2 default test devices on 2121 & 2122)")
    parser.add_argument("--root", default="", help="Root directory for single-server mode")
    parser.add_argument("--user", default=None, help="Optional username")
    parser.add_argument("--password", default="", help="Optional password (used with --user)")
    args = parser.parse_args()

    base_dir = pathlib.Path(__file__).resolve().parent
    servers = []

    if args.port > 0:
        root = args.root or str(base_dir / "devices" / f"device_{args.port}")
        srv = LocalFtpServer(args.host, args.port, root, f"port {args.port}", args.user, args.password)
        servers.append((srv, f"Device ({args.host}:{args.port})", root))
    else:
        dev1_root = str(base_dir / "devices" / "device1")
        dev2_root = str(base_dir / "devices" / "device2")
        servers.append((LocalFtpServer(args.host, 2121, dev1_root, "Device 1", args.user, args.password),
                        f"Device 1 ({args.host}:2121)", dev1_root))
        servers.append((LocalFtpServer(args.host, 2122, dev2_root, "Device 2", args.user, args.password),
                        f"Device 2 ({args.host}:2122)", dev2_root))

    threads = []
    for srv, label, root in servers:
        t = threading.Thread(target=srv.serve_forever, daemon=True)
        t.start()
        threads.append(t)
        print(f"[FTP] Listening on {label} -> root: {root}", flush=True)

    print("Press Ctrl+C to stop.", flush=True)
    try:
        while True:
            for t in threads:
                t.join(timeout=0.5)
    except KeyboardInterrupt:
        print("\nStopping FTP servers...", flush=True)
        for srv, _, _ in servers:
            srv.shutdown()
            srv.server_close()


if __name__ == "__main__":
    main()
