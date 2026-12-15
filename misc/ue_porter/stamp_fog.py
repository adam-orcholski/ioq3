# Write fog color and depth onto the fog actors of an imported level.
# Depth is fogparms, converted to centimeters. The picture reads the tags.

import os
import unreal


def fail(text):
    print("IMPORT FAIL " + text)
    raise SystemExit(1)


def fog_rows(path):
    rows = []
    with open(path, "r", encoding="utf-8", errors="replace") as handle:
        for raw in handle:
            line = raw.strip()
            if not line.startswith("fog "):
                continue
            parts = line.split()
            if len(parts) < 2 or not parts[1].isdigit():
                continue
            if len(parts) < 24 or parts[22] != "depth":
                fail("fog line is incomplete: " + line)
            rows.append({
                "index": int(parts[1]),
                "color": (float(parts[19]), float(parts[20]), float(parts[21])),
                "depth_cm": float(parts[23]) * 2.54,
            })
    return rows


def stamp(level_path, manifest):
    rows = fog_rows(manifest)
    if not rows:
        print("IMPORT fog none in " + manifest)
        return
    if not unreal.EditorLoadingAndSavingUtils.load_map(level_path):
        fail("could not load " + level_path)
    actors = unreal.EditorLevelLibrary.get_all_level_actors()
    found = 0
    for actor in actors:
        label = actor.get_actor_label()
        if not label.startswith("fog") or not label[3:].isdigit():
            continue
        index = int(label[3:])
        row = None
        for item in rows:
            if item["index"] == index:
                row = item
                break
        if row is None:
            fail(label + " has no manifest row")
        color = row["color"]
        tags = [
            "fogc:{0:.6f},{1:.6f},{2:.6f}".format(color[0], color[1], color[2]),
            "fogd:{0:.4f}".format(row["depth_cm"]),
        ]
        actor.set_editor_property("tags", tags)
        found += 1
        print("IMPORT fog tag " + label + " " + tags[1])
    if found != len(rows):
        fail("stamped {0} of {1}".format(found, len(rows)))
    if not unreal.EditorLevelLibrary.save_current_level():
        fail("could not save " + level_path)
    print("IMPORT fog stamped " + level_path)


def main():
    root = os.environ.get("IOQ3_PORTER_DIR", "")
    if not root:
        fail("IOQ3_PORTER_DIR is empty")
    # Only levels that are already imported. A missing umap is not a failure.
    for stem in ("q3dm4", "q3dm9"):
        manifest = os.path.join(root, stem + ".txt")
        level = "/Game/Porter/{0}_picture".format(stem)
        if not os.path.isfile(manifest):
            continue
        if not unreal.EditorAssetLibrary.does_asset_exist(level):
            continue
        stamp(level, manifest)


if __name__ == "__main__":
    main()
