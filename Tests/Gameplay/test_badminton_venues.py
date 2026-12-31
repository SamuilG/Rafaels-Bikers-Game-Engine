"""Run with python -B Tests/Gameplay/test_badminton_venues.py from the repository."""
import json
from pathlib import Path
import struct
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "Tools/Badminton"))
from build_scene import ASSEMBLIES, PACKAGE, entity, refresh_venue


def load_venue(level, model):
    scene = json.loads((PACKAGE / f"Scenes/{level}.scene.json").read_bytes())
    source = next(item for item in scene["models"] if item["id"] == model)
    with (PACKAGE / source["asset"]).open("rb") as f:
        magic, version, _, size, kind = struct.unpack("<4sIII4s", f.read(20))
        if (magic, version, kind) != (b"glTF", 2, b"JSON"):
            raise ValueError(f"Invalid GLB or missing LFS content for {model}")
        return scene, json.loads(f.read(size))


class EditableVenueTests(unittest.TestCase):
    def check_venue(self, level, model, lamp_name, count, parts_per_lamp):
        doc, gltf = load_venue(level, model)
        by_id = {e["id"]: e for e in doc["entities"]}
        self.assertEqual(len(by_id), len(doc["entities"]))
        for key in ASSEMBLIES.intersection(by_id):
            self.assertTrue(by_id[key]["pickAsGroup"])
        bindings = [e for e in by_id.values() if e.get("model", {}).get("instance") == model]
        owners = {e["model"]["part"]: e for e in bindings}
        self.assertEqual(len(owners), len(bindings))
        roots = gltf["scenes"][gltf.get("scene", 0)]["nodes"]
        self.assertLess(len(gltf["meshes"]), len(roots), "repeated fixtures should share geometry")
        index = 0
        lamps = []
        for n in roots:
            node = gltf["nodes"][n]
            key = model + "-" + node["extras"]["editId"]
            group = by_id[key]
            primitives = gltf["meshes"][node["mesh"]]["primitives"]
            if lamp_name in node["name"]:
                lamps.append(group)
                self.assertEqual(len(primitives), parts_per_lamp)
            for _ in primitives:
                child = owners[index]
                self.assertFalse(child["status"]["physics"])
                if len(primitives) == 1:
                    self.assertEqual(child["id"], key)
                else:
                    self.assertTrue(group["pickAsGroup"])
                    self.assertEqual(child["parent"], key)
                index += 1
        self.assertEqual(index, len(bindings))
        self.assertEqual(len(lamps), count)
        self.assertEqual(len({lamp["id"] for lamp in lamps}), count)

        # Simulate a user's edit, then regenerate the bindings in memory.
        doc["entities"].append(entity("fixture-test", "Edited lights"))
        lamp = lamps[0]
        lamp["parent"] = "fixture-test"
        lamp["transform"][12] += 1.25
        lamp["status"]["visible"] = False
        before = json.dumps({e["id"]: e for e in doc["entities"]}, sort_keys=True)
        refresh_venue(doc, model, gltf)
        after = json.dumps({e["id"]: e for e in doc["entities"]}, sort_keys=True)
        self.assertEqual(before, after)

    def test_depot(self):
        self.check_venue("Main", "Depot02", "Lamp ", 10, 5)

    def test_racket_hall(self):
        self.check_venue("RacketClash", "RacketHall", "ceiling lamp", 6, 2)


if __name__ == "__main__":
    unittest.main()
