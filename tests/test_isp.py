"""Exercise the identity log and CLI argument boundary without opening a port."""
import contextlib
import io
from pathlib import Path
import subprocess
import sys
import tempfile
from unittest import TestCase, main, mock

from tools.isp_info import identify


class Identification(TestCase):
    @mock.patch("tools.isp_info.subprocess.run")
    def test_info_only(self, run):
        port = Path("/dev/ttyUSB999")
        with tempfile.TemporaryDirectory() as tmp, contextlib.redirect_stdout(io.StringIO()):
            folder = Path(tmp)
            for status, text, ok in [
                (0, "  Name: STC8G2K64S4\n  Magic: F764\n", True),
                (0, "  Name: STC8G2K64S2\n  Magic: F76C\n", False),
                (1, "  Name: STC8G2K64S4\n  Magic: F764\n", False),
            ]:
                run.return_value = subprocess.CompletedProcess([], status, text)
                if ok:
                    identify(port, folder)
                else:
                    with self.assertRaises(SystemExit):
                        identify(port, folder)
                self.assertEqual(run.call_args.args[0], [
                    sys.executable, "-I", "-m", "stcgal", "-P", "auto", "--port=/dev/ttyUSB999"])
            run.side_effect = subprocess.TimeoutExpired("stcgal", 45)
            with self.assertRaises(SystemExit):
                identify(port, folder)
            self.assertEqual(len(list(folder.glob("isp-info-*.txt"))), 4)


if __name__ == "__main__":
    main()
