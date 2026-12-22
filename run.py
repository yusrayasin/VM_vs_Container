"""Start the dashboard: python3 visualizer/run.py [port]"""
import sys

from server import ROOT, make_server


def main():
    engine = ROOT / "build" / "vmvc"
    if not engine.exists():
        sys.exit("Engine not built. Run: make")
    port = int(sys.argv[1]) if len(sys.argv) > 1 else 8000
    try:
        server = make_server(engine, port)
    except OSError as exc:
        sys.exit(f"Cannot use port {port}: {exc}. Try: python3 visualizer/run.py 8001")
    print(f"Open http://127.0.0.1:{port}  (Ctrl+C to stop)", flush=True)
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass
    finally:
        server.engine.close()
        server.server_close()


if __name__ == "__main__":
    main()
