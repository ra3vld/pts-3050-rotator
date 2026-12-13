"""Start only isolated localhost simulators, discard their state afterwards."""
from pathlib import Path
import os
import socket
import subprocess
import sys
import tempfile
import time

ROOT = Path(__file__).resolve().parents[1]
G = ROOT.parents[1] / 'g5500-controller'
USC = ROOT.parents[2] / 'hamradio' / 'universal-shack-controller'


def serve(cwd, script, args, port, env):
    process = subprocess.Popen([sys.executable, '-B', script, *args], cwd=cwd, env=env)
    try:
        for _ in range(100):
            if process.poll() is not None:
                raise RuntimeError(script + ' terminated')
            try:
                with socket.create_connection(('127.0.0.1', port), timeout=.1):
                    return process
            except OSError:
                time.sleep(.05)
        raise TimeoutError(script)
    except BaseException:
        process.terminate()
        process.wait()
        raise


if __name__ == '__main__':
    build = subprocess.check_output([sys.executable, '-B', 'tools/check_native.py',
                                     '--build-only', 'simulator', '-j', '3'], cwd=G, text=True)
    binary = next(line for line in build.splitlines() if line.endswith('/simulator'))
    with tempfile.TemporaryDirectory(prefix='pd3050-web-') as folder:
        processes = []
        try:
            processes.append(serve(USC, 'tools/serve.py', ['--port', '19867', '--state', folder],
                                   19867, os.environ))
            processes.append(serve(G, 'tools/simulator.py', [
                '--http-port', '19868', '--tcp-port', '19870', '--n1mm-port', '19871',
                '--pst-port', '19872', '--report-port', '19875'], 19868, dict(os.environ, SIM_CORE=binary)))
            subprocess.run([os.environ.get('NODE', 'node'), 'tests/control_web.cjs'],
                           cwd=ROOT, timeout=50, check=True)
        finally:
            for process in processes:
                process.terminate()
                process.wait(timeout=5)
