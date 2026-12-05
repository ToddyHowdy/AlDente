"""Check Steam launch feedback without a Steam install or display."""
from pathlib import Path
import queue
import sys
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
from launcher import Launcher


class LaunchSteamTests(unittest.TestCase):
    def setUp(self):
        self.launcher = SimpleNamespace(events=queue.Queue())
        self.session = object()

    def run_handler(self, returncode):
        with patch('launcher.steam_command', return_value=['/bin/sh', '-c', f'exit {returncode}']):
            Launcher.launch_steam(self.launcher, Path('/game'), self.session)

    def test_handler_failure_prompts_manual_launch(self):
        self.run_handler(1)
        event, (session, message) = self.launcher.events.get_nowait()
        self.assertEqual(event, 'steam_failure')
        self.assertIs(session, self.session)
        self.assertIn('status 1', message)
        self.assertIn('Start the game manually', message)

    def test_handler_success_is_quiet(self):
        self.run_handler(0)
        self.assertTrue(self.launcher.events.empty())

    def test_missing_handler_also_prompts_manual_launch(self):
        with tempfile.TemporaryDirectory() as directory:
            with patch('launcher.steam_command', return_value=[str(Path(directory) / 'not-installed')]):
                Launcher.launch_steam(self.launcher, Path('/game'), self.session)
        event, (_, message) = self.launcher.events.get_nowait()
        self.assertEqual(event, 'steam_failure')
        self.assertIn('Start the game manually', message)


if __name__ == '__main__':
    unittest.main()
