"""Run with python -B -m unittest discover Tests/Build -p test_steer_assets.py."""
import json
from pathlib import Path
import struct
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "Tools"))
import steer_assets as assets


def glb(**model):
    chunk = json.dumps(model).encode()
    chunk += b" " * (-len(chunk) % 4)
    return struct.pack("<4sIII4s", b"glTF", 2, len(chunk) + 20, len(chunk), b"JSON") + chunk


class RuntimeAssets(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.engine = Path(temporary.name).resolve()
        self.root = self.engine / "示例项目" / "Assets"
        for name in assets.SHARED:
            self.put(name, root=self.engine / "Assets")

    def put(self, key, data=b"test", root=None):
        path = (root or self.root) / key
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data)
        return path

    def collect(self, **scene):
        return assets.collect_assets(self.engine, self.root, "scene", "main", scene)

    def test_scene_assets_and_external_dependencies(self):
        self.put("Models/unused.glb")
        self.put("Models/灯.glb", glb(buffers=[{"uri": "mesh.bin"}],
                                     images=[{"uri": "../Textures/road%20sign.png"},
                                             {"bufferView": 0}, {"uri": "data:image/png;base64,AA=="}]))
        expected = {key: self.put(key) for key in ("Textures/road sign.png", "Models/mesh.bin",
                    "Skybox/day.hdr", "Textures/smoke.png", "icons/fire.png", "Splash/Splash.png")}
        files = self.collect(models=[{"asset": "Assets/Models/灯.glb"}],
                             particles=[{"texture": "Assets/Textures/smoke.png", "icon": "Assets/icons/fire.png"}],
                             renderSettings={"environment": {"skyboxAsset": "Skybox/day.hdr"}})
        self.assertEqual(set(files), {*expected, *assets.SHARED, "Models/灯.glb"})
        for key, source in expected.items():
            self.assertEqual(files[key], source)
        self.assertEqual(files["Textures/PortalWaveCells.png"], self.engine / "Assets/Textures/PortalWaveCells.png")

    def test_inactive_skybox_is_optional(self):
        environment = {"skyboxAsset": "Skybox/missing.hdr", "atmosphere": {"enabled": True}}
        self.collect(renderSettings={"environment": environment})
        environment["atmosphere"]["enabled"] = False
        with self.assertRaisesRegex(FileNotFoundError, "missing.hdr"):
            self.collect(renderSettings={"environment": environment})

    def test_reject_bad_or_missing_sidecars(self):
        self.put("Textures/missing.png", root=self.engine / "Assets")
        for uri in ("../../outside.bin", "%2e%2e/%2e%2e/outside.bin", "https://example.org/a",
                    "/drive", "%5cserver", "C%3A/test", "bad%00.png", "bad%X0.png"):
            with self.subTest(uri=uri), self.assertRaises(ValueError):
                self.put("Models/sign.glb", glb(images=[{"uri": uri}]))
                self.collect(models=[{"asset": "Assets/Models/sign.glb"}])
        self.put("Models/sign.glb", glb(images=[{"uri": "../Textures/missing.png"}]))
        with self.assertRaisesRegex(FileNotFoundError, "missing.png"):
            self.collect(models=[{"asset": "Assets/Models/sign.glb"}])

    def test_bikers_levels_and_ui_references(self):
        for model in (*assets.BIKERS_MODELS, "Level", "rocket2", "Leeds"):
            self.put(f"Models/{model}.glb", glb())
        for sound in (*assets.BIKERS_SOUNDS, "rocket_launch", "RadioMusic/theme"):
            self.put(f"Sounds/{sound}.mp3")
        for image in ("UiSpeed", "controlJump", "controlHorn", "controlSound", "hornSkill",
                      "jumpSkill", "radioSkill", "menu"):
            self.put(f"Textures/{image}.png")
        for screen in assets.BIKERS_SCREENS:
            self.put(f"ui/{screen}.ui.json", b'{"themePath":"Assets/ui/dark.ui.theme.json"}')
        self.put("ui/dark.ui.theme.json", b'{"fonts":{"Default":"Assets/Fonts/my.ttf"},'
                                          b'"style":{"texturePath":"Assets/Textures/menu.png"}}')
        self.put("Fonts/my.ttf")
        self.put("DELETE_LATER/em1.gltf", b'{"buffers":[{"uri":"em1.bin"}]}')
        self.put("DELETE_LATER/em1.bin")
        first = assets.collect_assets(self.engine, self.root, "bikers", "level1", {})
        second = assets.collect_assets(self.engine, self.root, "bikers", "level2",
                                       {"models": [{"asset": "Assets/Models/Leeds.glb"}]})
        for key in ("DELETE_LATER/em1.bin", "Models/Level.glb", "Models/rocket2.glb"):
            self.assertIn(key, first)
            self.assertNotIn(key, second)
        self.assertIn("Models/Leeds.glb", second)
        self.assertNotIn("Models/Leeds.glb", first)
        for files in (first, second):
            for key in ("Fonts/my.ttf", "Textures/menu.png", "Sounds/RadioMusic/theme.mp3",
                        "Sounds/wasted.mp3", "Models/newspapaer.glb"):
                self.assertIn(key, files)


if __name__ == "__main__":
    unittest.main()
