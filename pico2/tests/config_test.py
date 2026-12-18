"""Check both microphone profiles and reject common wiring/config mistakes."""
from pathlib import Path
import sys
import tempfile
import unittest

import yaml

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from configure import configure

BASE = Path(__file__).resolve().parents[1]


class ConfigTest(unittest.TestCase):
    def check_config(self, *, audio=None, led=None, encoder=None):
        doc = yaml.safe_load((BASE / "example-config.yaml").read_text(encoding="utf-8"))
        doc["SHADER_FOLDER"] = str(BASE / "shaders")
        doc["AUDIO_SETTINGS"].update(audio or {})
        doc["LED_SETTINGS"].update(led or {})
        if encoder is not None:
            doc["ROTARY_ENCODER"] = encoder
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "config.yaml"
            path.write_text(yaml.safe_dump(doc), encoding="utf-8")
            return configure(path)[1]

    def test_profiles(self):
        self.assertIn('microphone[] = "T5848"', self.check_config())
        header = self.check_config(audio={"MICROPHONE": "INMP441", "I2S_SLOT": "RIGHT"})
        self.assertIn('microphone[] = "INMP441"', header)
        self.assertIn("slot = 1", header)
        self.assertIn("capture_audio = false", self.check_config(audio={"MICROPHONE": "NONE"}))

    def test_invalid(self):
        checks = (
            ("consecutive", {"audio": {"I2S_WS_PIN": 21}}, r"SCK_PIN \+ 1"),
            ("overlap", {"encoder": {"PIN_CLK": 16, "PIN_DT": 18}}, "must be distinct"),
            ("size", {"led": {"HEIGHT": 2}}, "cannot exceed 144"),
            ("rate", {"audio": {"MICROPHONE": "INMP441", "SAMPLE_RATE": 51000}}, "SAMPLE_RATE"),
            ("cutoffs", {"audio": {"BAND_CUTOFF_FREQUENCIES": [20, 250]}}, r"FREQUENCY_BANDS \+ 1"),
        )
        for name, update, message in checks:
            with self.subTest(name=name), self.assertRaisesRegex(ValueError, message):
                self.check_config(**update)


if __name__ == "__main__":
    unittest.main()
