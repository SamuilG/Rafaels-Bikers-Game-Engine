"""Run with python -B -m unittest discover Tests/Build -p test_steer_package.py."""
from argparse import Namespace
from contextlib import nullcontext
import hashlib
import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import Mock, patch
import zipfile

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "Tools"))
import steer_package as export


class GamePackaging(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name).resolve()
        self.project = self.root / "测试 Game.steerproj"
        self.output = self.root / "output"
        self.assets = self.root / "Assets"
        (self.assets / "Shaders").mkdir(parents=True)
        (self.root / "Scenes").mkdir()
        self.scene = self.root / "Scenes/Test.scene.json"
        self.scene.write_text("{}")
        self.descriptor = {
            "schemaVersion": 2, "assetRoot": "Assets", "name": "Example", "contentModule": "scene",
            "startupScene": "other", "scenes": [
                {"id": "other", "name": "Other", "path": "Scenes/Missing.scene.json"},
                {"id": "test", "name": "Test", "path": "Scenes/Test.scene.json"}]}
        export.write_json(self.project, self.descriptor)
        self.args = Namespace(project=self.project, output_dir=self.output, scene="test",
                              name=None, destination=None, no_zip=False, skip_build=True)
        self.job = Mock()
        # Keep the production copy/validation/publish flow. Stub the host tools and compiler outputs.
        player = self.root / "player.exe"
        player.write_bytes(b"test player")
        (self.root / "gamecontrollerdb.txt").write_bytes(b"test controllers")
        mocks = patch.multiple(export, ROOT=self.root, PLAYER=player, player_lock=nullcontext,
                               collect_assets=lambda *args: {})
        mocks.start()
        self.addCleanup(mocks.stop)

    def test_isolated_scene_filename_manifest_and_repeated_builds(self):
        sky = self.assets / "Skybox/Test.png"
        sky.parent.mkdir()
        sky.write_bytes(b"scene-specific sky")
        export.package(self.args, self.job)
        result = self.job.report.call_args.kwargs
        folder = Path(result["exe"]).parent
        staged = self.job.run.call_args.kwargs["cwd"]
        self.assertEqual(staged.name, folder.name)
        self.assertFalse(staged.exists())
        self.job.run.assert_called_once_with([staged / Path(result["exe"]).name, "--validate"], cwd=staged)
        descriptor = export.read_json(folder / "Game.json")
        self.assertEqual(descriptor["startupScene"], "test")
        self.assertEqual([s["path"] for s in descriptor["scenes"]], ["Scenes/Test.scene.json"])
        self.assertEqual((folder / "Assets/Skybox/Test.png").read_bytes(), sky.read_bytes())
        manifest = export.read_json(folder / "Manifest.json")
        with zipfile.ZipFile(result["archive"]) as archive:
            self.assertEqual(len(archive.namelist()), len(manifest["files"]) + 1)
            for item in manifest["files"]:
                contents = archive.read(folder.name + "/" + item["path"])
                self.assertEqual(hashlib.sha256(contents).hexdigest(), item["sha256"])
        self.args.no_zip = True
        export.package(self.args, self.job)
        self.assertTrue(folder.is_dir())
        self.assertNotEqual(result["output"], self.job.report.call_args.kwargs["output"])
        self.assertEqual(len(list(self.output.glob("*/*.zip"))), 1)

    def test_badminton_includes_direct_play_instructions(self):
        self.descriptor["runtimeModule"] = "badminton"
        self.descriptor["scenes"][1]["id"] = self.args.scene = "main"
        second_level_assets = ("Models/RacketHall.glb", "Sounds/duel_parry.wav", "Sounds/duel_court.wav")
        for asset in second_level_assets:
            path = self.assets / asset
            path.parent.mkdir(exist_ok=True)
            path.write_bytes(b"second level asset")
        export.write_json(self.project, self.descriptor)
        export.package(self.args, self.job)
        folder = Path(self.job.report.call_args.kwargs["exe"]).parent
        self.assertEqual(export.read_json(folder / "Game.json")["runtimeModule"], "badminton")
        instructions = (folder / "README.txt").read_text(encoding="utf-8-sig")
        for asset in second_level_assets:
            self.assertEqual((folder / "Assets" / asset).read_bytes(), b"second level asset")
        for key in ("F10", "IPv4", "TCP 28770", "Enter", "F2", "拍锋", "推拍", "五局三胜", "右键招架", "抓防"):
            self.assertIn(key, instructions)

    def test_no_partial_packages_or_overwrites(self):
        self.job.run.side_effect = RuntimeError("player rejected scene")
        with self.assertRaisesRegex(RuntimeError, "rejected scene"):
            export.package(self.args, self.job)
        self.assertEqual(list(self.output.iterdir()), [])
        self.args.destination = self.output / "Existing"
        old_zip = self.output / "Existing.zip"
        old_zip.write_bytes(b"previous build")
        with self.assertRaises(FileExistsError):
            export.package(self.args, self.job)
        self.assertEqual(old_zip.read_bytes(), b"previous build")
        self.assertFalse(self.args.destination.exists())

    def test_reject_invalid_inputs_before_build(self):
        for name in ("../game", "C:\\game", "Game ", "Bad|Name", "NUL", ".", "..", ""):
            with self.subTest(name=name), self.assertRaises(ValueError):
                export.safe_name(name)
        with self.assertRaises(ValueError):
            export.select_scene(self.project, "invalid")
        self.descriptor["scenes"][1]["path"] = "../Test.scene.json"
        export.write_json(self.project, self.descriptor)
        with self.assertRaises(ValueError):
            export.select_scene(self.project, "test")
        for data in (b"", b"version https://git-lfs.github.com/spec/v1\n"):
            self.scene.write_bytes(data)
            with self.assertRaises(ValueError):
                export.copy_resource(self.scene, self.output / "asset.bin")

    def test_legacy_camera_is_only_changed_in_the_staged_copy(self):
        export.write_json(self.project, {"schemaVersion": 1, "contentModule": "bikers", "name": "Bikers",
                                        "startupScene": "level1", "assetRoot": "Assets"})
        snapshot = self.scene.parent / "Main.snapshot.json"
        for doc in (None, {}, {"Entities": [{"Name": "::PlayerCamera", "Camera": {"Mode": "Free"}}]}):
            if doc is not None:
                export.write_json(snapshot, doc)
            selection = export.select_scene(self.project, None)
            self.assertEqual(selection.document["Entities"][0]["Camera"]["Mode"], "Follow")
            if doc is None:
                self.assertFalse(snapshot.exists())
            else:
                self.assertEqual(export.read_json(snapshot), doc)

    def test_legacy_generic_project(self):
        export.write_json(self.project, {"schemaVersion": 1, "contentModule": "scene", "name": "Legacy",
                                        "startupScene": "main", "assetRoot": "Assets",
                                        "sceneSnapshot": "Scenes/Test.scene.json"})
        selection = export.select_scene(self.project, None)
        self.assertEqual(selection.descriptor()["schemaVersion"], 2)
        self.assertEqual(selection.entry["path"], "Scenes/Test.scene.json")
