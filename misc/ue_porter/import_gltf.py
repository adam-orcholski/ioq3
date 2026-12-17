# Import one ue_porter glTF into a new level.
# Opaque meshes are named modelN and get Nanite. modelN_blend and the
# sky dome stay normal meshes. Each world mesh has one material slot
# per texture. Fog brushes become translucent boxes on the axial bounds.
# An MD3 with morph targets imports as a skeletal mesh and
# stays non-Nanite. Actor scale stays 1. The live picture's startup map
# is left alone. The glTF path comes from IOQ3_PORTER_GLTF.

import json
import os
import re
import shutil
import struct
import sys

import unreal


# Mesh-only must not invent an actor the picture level does not have, and a
# dropped flare quad must not import as a smaller solid count.
KNOWN_MESHES = {
    "q3dm1": {"model0": 13105, "model0_2": 2679, "model0_blend": 208, "sky": 740},
    "q3dm2": {
        "model0": 22490,
        "model0_2": 2532,
        "model0_blend": 847,
        "sky": 740,
        "model1": 12,
        "model2": 12,
    },
    "q3dm4": {"model0": 24749, "model0_blend": 2623, "sky": 744},
    "q3dm6": {"model0": 29108, "model0_blend": 652, "sky": 744},
}


def quake_blend_name(material):
    extras = material.get("extras") or {}
    name = extras.get("quakeBlend", "opaque")
    if name not in ("opaque", "translucent", "additive", "sky"):
        fail("unknown quake blend " + str(name))
    return name


def apply_quake_blend(mesh, gltf_mesh, doc):
    # glTF has no additive mode. Translucent and additive both import as
    # alpha blend, then additive overrides the instance blend mode.
    slots = mesh.get_editor_property("static_materials")
    counts = {"opaque": 0, "translucent": 0, "additive": 0, "sky": 0}
    targets = {
        "opaque": unreal.BlendMode.BLEND_OPAQUE,
        "sky": unreal.BlendMode.BLEND_OPAQUE,
        "translucent": unreal.BlendMode.BLEND_TRANSLUCENT,
        "additive": unreal.BlendMode.BLEND_ADDITIVE,
    }
    for index, prim in enumerate(gltf_mesh.get("primitives", [])):
        want = quake_blend_name(doc["materials"][prim["material"]])
        counts[want] += 1
        iface = slots[index].get_editor_property("material_interface")
        if iface is None:
            fail(mesh.get_name() + " slot " + str(index) + " has no material")
        # Interchange imports every alphaMode BLEND as translucent, including
        # a lightmap multiply that the porter later calls opaque. Always write
        # the family, so a corrected opaque slot does not stay see-through.
        overrides = iface.get_editor_property("base_property_overrides")
        overrides.set_editor_property("override_blend_mode", True)
        overrides.set_editor_property("blend_mode", targets[want])
        iface.set_editor_property("base_property_overrides", overrides)
        unreal.MaterialEditingLibrary.update_material_instance(iface)
        got = iface.get_editor_property("base_property_overrides").get_editor_property("blend_mode")
        if got != targets[want]:
            fail(mesh.get_name() + " slot " + str(index) + " blend is " + str(got))
        if not unreal.EditorAssetLibrary.save_loaded_asset(iface):
            fail("could not save blend on " + mesh.get_name())
    print("IMPORT blend {0} opaque {1} sky {2} translucent {3} additive {4}".format(
        mesh.get_name(), counts["opaque"], counts["sky"], counts["translucent"], counts["additive"]))
    return counts


def lightmap_parent():
    here = os.path.dirname(os.path.abspath(__file__))
    if here not in sys.path:
        sys.path.insert(0, here)
    import make_spike_materials
    make_spike_materials.make_q3_lightmap()
    parent = unreal.EditorAssetLibrary.load_asset("/Game/Spike/M_Q3Lightmap")
    if parent is None:
        fail("M_Q3Lightmap is missing")
    return parent


def glow_parent():
    here = os.path.dirname(os.path.abspath(__file__))
    if here not in sys.path:
        sys.path.insert(0, here)
    import make_spike_materials
    make_spike_materials.make_q3_glow()
    parent = unreal.EditorAssetLibrary.load_asset("/Game/Spike/M_Q3Glow")
    if parent is None:
        fail("M_Q3Glow is missing")
    return parent


def extra_float(extras, key, default):
    if key not in extras:
        return default
    try:
        return float(extras[key])
    except (TypeError, ValueError):
        fail("glow " + key + " is not a number")


def load_glow_texture(uri, clamp, cache):
    # The pulse is not a glTF image. Interchange would shift the lightmap
    # index if it were. The porter already wrote the PNG beside the glTF.
    if uri in cache:
        return cache[uri]
    gltf = os.environ.get("IOQ3_PORTER_GLTF", "")
    full = os.path.normpath(os.path.join(os.path.dirname(gltf), uri.replace("/", os.sep)))
    if not os.path.isfile(full):
        fail("glow image missing " + uri)
    stem = os.path.splitext(os.path.basename(full))[0].replace(".", "_")
    dest = "/Game/Porter/" + os.path.splitext(os.path.basename(gltf))[0]
    asset_path = dest + "/" + stem
    if not unreal.EditorAssetLibrary.does_asset_exist(asset_path):
        task = unreal.AssetImportTask()
        task.filename = full
        task.destination_path = dest
        task.destination_name = stem
        task.automated = True
        task.save = True
        task.replace_existing = True
        unreal.AssetToolsHelpers.get_asset_tools().import_asset_tasks([task])
    tex = unreal.EditorAssetLibrary.load_asset(asset_path)
    if tex is None:
        fail("could not import glow " + uri)
    address = unreal.TextureAddress.TA_CLAMP if clamp else unreal.TextureAddress.TA_WRAP
    tex.set_editor_property("address_x", address)
    tex.set_editor_property("address_y", address)
    if not unreal.EditorAssetLibrary.save_loaded_asset(tex):
        fail("could not save glow " + stem)
    got = tex.get_editor_property("address_x")
    if got != address:
        fail(stem + " address is " + str(got))
    cache[uri] = tex
    return tex


def set_glow_scalars(iface, extras):
    values = {
        "Wave": extra_float(extras, "wave", 0.0),
        "WaveBase": extra_float(extras, "waveBase", 0.0),
        "WaveAmp": extra_float(extras, "waveAmp", 0.0),
        "WavePhase": extra_float(extras, "wavePhase", 0.0),
        "WaveFreq": extra_float(extras, "waveFreq", 0.0),
        "ScrollS": extra_float(extras, "scrollS", 0.0),
        "ScrollT": extra_float(extras, "scrollT", 0.0),
        "ScaleS": extra_float(extras, "scaleS", 1.0),
        "ScaleT": extra_float(extras, "scaleT", 1.0),
        "Stretch": extra_float(extras, "stretch", 0.0),
        "StretchBase": extra_float(extras, "stretchBase", 0.0),
        "StretchAmp": extra_float(extras, "stretchAmp", 0.0),
        "StretchPhase": extra_float(extras, "stretchPhase", 0.0),
        "StretchFreq": extra_float(extras, "stretchFreq", 0.0),
        "GlowAmount": 1.0,
    }
    for name, value in values.items():
        if not unreal.MaterialEditingLibrary.set_material_instance_scalar_parameter_value(iface, name, value):
            fail(iface.get_name() + " rejected " + name)
    amount = iface.get_scalar_parameter_value("GlowAmount")
    if abs(float(amount) - 1.0) > 0.001:
        fail(iface.get_name() + " GlowAmount is " + str(amount))


def albedo_texture(mat):
    try:
        values = mat.get_editor_property("texture_parameter_values")
    except Exception:
        values = []
    for item in values:
        try:
            value = item.get_editor_property("parameter_value")
        except Exception:
            value = None
        if value is None:
            continue
        if "lightmap" in value.get_name().lower():
            continue
        return value
    return None


def prepare_lightmap_texture(tex):
    # The atlas is linear. sRGB would crush the dark luxels. No mips, so a
    # chart on the page edge does not blend into the next page.
    tex.set_editor_property("srgb", False)
    tex.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_VECTOR_DISPLACEMENTMAP)
    tex.set_editor_property("mip_gen_settings", unreal.TextureMipGenSettings.TMGS_NO_MIPMAPS)
    tex.set_editor_property("address_x", unreal.TextureAddress.TA_CLAMP)
    tex.set_editor_property("address_y", unreal.TextureAddress.TA_CLAMP)
    if not unreal.EditorAssetLibrary.save_loaded_asset(tex):
        fail("could not save the lightmap texture")
    if bool(tex.get_editor_property("srgb")):
        fail("lightmap texture stayed sRGB")


def find_lightmap_texture(dest):
    found = None
    for path in unreal.EditorAssetLibrary.list_assets(dest, recursive=True, include_folder=False):
        asset = unreal.EditorAssetLibrary.load_asset(path)
        if isinstance(asset, unreal.Texture2D) and "lightmap" in asset.get_name().lower():
            if found is not None:
                fail("more than one lightmap texture in " + dest)
            found = asset
    return found


def apply_lightmaps(mesh, gltf_mesh, doc, parent, light_tex, glow_mat, glow_stats):
    # Opaque walls sample the atlas. A lightmap-plus-pulse slot uses M_Q3Glow
    # so the last additive map keeps moving. Lamp flares and see-through
    # lightmap slots are reparented after this. Dress still matches the slot
    # name, and Albedo is the texture it hands to lava and the other replacements.
    if light_tex is None:
        return 0
    slots = mesh.get_editor_property("static_materials")
    wired = 0
    cache = glow_stats["cache"]
    for index, prim in enumerate(gltf_mesh.get("primitives", [])):
        material = doc["materials"][prim["material"]]
        extras = material.get("extras") or {}
        glow_uri = extras.get("glow") or ""
        if "TEXCOORD_1" not in prim.get("attributes", {}):
            if glow_uri:
                fail(mesh.get_name() + " slot " + str(index) + " glow has no lightmap uv")
            continue
        want = quake_blend_name(material)
        if want != "opaque":
            if glow_uri:
                fail(mesh.get_name() + " slot " + str(index) + " glow is see-through")
            continue
        vertex_lit = int(float(extras.get("vertexLit") or 0)) != 0
        if vertex_lit and "COLOR_0" not in prim.get("attributes", {}):
            fail(mesh.get_name() + " slot " + str(index) + " is vertex lit and has no vertex color")
        iface = slots[index].get_editor_property("material_interface")
        if iface is None:
            fail(mesh.get_name() + " slot " + str(index) + " has no material")
        albedo = albedo_texture(iface)
        if albedo is None:
            fail(mesh.get_name() + " slot " + str(index) + " has no albedo")
        use = parent
        if vertex_lit:
            use = load_spike("M_Q3VertexLit")
            print("IMPORT vertexlit " + mesh.get_name() + " slot " + str(index))
        elif glow_uri:
            if glow_mat is None:
                fail(mesh.get_name() + " slot " + str(index) + " has a glow and no glow parent")
            use = glow_mat
        unreal.MaterialEditingLibrary.set_material_instance_parent(iface, use)
        if not unreal.MaterialEditingLibrary.set_material_instance_texture_parameter_value(iface, "Albedo", albedo):
            fail(mesh.get_name() + " slot " + str(index) + " rejected Albedo")
        if not vertex_lit:
            if not unreal.MaterialEditingLibrary.set_material_instance_texture_parameter_value(iface, "Lightmap", light_tex):
                fail(mesh.get_name() + " slot " + str(index) + " rejected Lightmap")
        if not unreal.MaterialEditingLibrary.set_material_instance_scalar_parameter_value(iface, "LightScale", 4.0):
            fail(mesh.get_name() + " slot " + str(index) + " rejected LightScale")
        if glow_uri:
            clamp = int(extra_float(extras, "glowClamp", 0.0)) != 0
            glow_tex = load_glow_texture(glow_uri, clamp, cache)
            if not unreal.MaterialEditingLibrary.set_material_instance_texture_parameter_value(iface, "Glow", glow_tex):
                fail(mesh.get_name() + " slot " + str(index) + " rejected Glow")
            set_glow_scalars(iface, extras)
            glow_stats["n"] += 1
        overrides = iface.get_editor_property("base_property_overrides")
        overrides.set_editor_property("override_blend_mode", True)
        overrides.set_editor_property("blend_mode", unreal.BlendMode.BLEND_OPAQUE)
        iface.set_editor_property("base_property_overrides", overrides)
        unreal.MaterialEditingLibrary.update_material_instance(iface)
        scale = iface.get_scalar_parameter_value("LightScale")
        if abs(float(scale) - 4.0) > 0.001:
            fail(mesh.get_name() + " slot " + str(index) + " LightScale is " + str(scale))
        if not unreal.EditorAssetLibrary.save_loaded_asset(iface):
            fail("could not save lightmap on " + mesh.get_name())
        wired += 1
    if wired:
        # GetNumUVChannels is on the editor subsystem. The mesh object does not
        # expose it. Opaque lightmap slots need the atlas on TEXCOORD_1.
        editor = unreal.get_editor_subsystem(unreal.StaticMeshEditorSubsystem)
        channels = int(editor.get_num_uv_channels(mesh, 0))
        if channels < 2:
            fail(mesh.get_name() + " has " + str(channels) + " uv channels")
    return wired


def sprite_mode(extras):
    if "sprite" not in extras:
        return 0
    try:
        mode = int(float(extras["sprite"]))
    except (TypeError, ValueError):
        fail("sprite mode is not a number")
    if mode not in (0, 1, 2):
        fail("sprite mode " + str(mode))
    return mode


def load_spike(name):
    asset = unreal.EditorAssetLibrary.load_asset("/Game/Spike/" + name)
    if asset is None:
        fail(name + " is missing")
    return asset


def ensure_picture_materials():
    # New parents, before the mesh replace. A bad node fails here and leaves
    # the saved meshes alone. Lightmap and glow parents are recreated later,
    # after the old meshes that reference them are gone.
    here = os.path.dirname(os.path.abspath(__file__))
    if here not in sys.path:
        sys.path.insert(0, here)
    import make_spike_materials
    # The saved sprite graph is the one the picture runs. The source file has
    # a later camera fallback that has not been compiled, and replacing the
    # asset would put that fallback on every flare.
    sprite = "/Game/Spike/M_Q3Sprite"
    if unreal.EditorAssetLibrary.does_asset_exist(sprite):
        print("IMPORT picture material M_Q3Sprite left in place")
    else:
        make_spike_materials.make_q3_sprite()
    make_spike_materials.make_q3_blend_lit()
    make_spike_materials.make_q3_vertex_lit()
    make_spike_materials.make_mark()
    make_spike_materials.make_scroll("M_ScrollBlend", unreal.BlendMode.BLEND_TRANSLUCENT, 0.08, 0.03, False)
    make_spike_materials.make_scroll("M_ScrollAdd", unreal.BlendMode.BLEND_ADDITIVE, 0.08, 0.03, False)
    for name in ("M_Q3Sprite", "M_Q3BlendLit", "M_Q3VertexLit", "M_MarkDecal", "M_ScrollBlend", "M_ScrollAdd"):
        load_spike(name)
    print("IMPORT picture materials sprite blend-lit vertex-lit mark scroll")


def set_instance_blend(iface, want):
    targets = {
        "opaque": unreal.BlendMode.BLEND_OPAQUE,
        "sky": unreal.BlendMode.BLEND_OPAQUE,
        "translucent": unreal.BlendMode.BLEND_TRANSLUCENT,
        "additive": unreal.BlendMode.BLEND_ADDITIVE,
    }
    overrides = iface.get_editor_property("base_property_overrides")
    overrides.set_editor_property("override_blend_mode", True)
    overrides.set_editor_property("blend_mode", targets[want])
    iface.set_editor_property("base_property_overrides", overrides)


def apply_flare_and_blend(mesh, gltf_mesh, doc, light_tex, editor):
    # Flares stay on the blend mesh. Each quad's center is in UV channels
    # 2 through 5. A see-through lightmap slot uses M_Q3BlendLit. A flare
    # does not sample the atlas.
    sprite_parent = load_spike("M_Q3Sprite")
    blend_parent = load_spike("M_Q3BlendLit")
    slots = mesh.get_editor_property("static_materials")
    prims = gltf_mesh.get("primitives", [])
    needs_sprite = False
    needs_blend = False
    for index, prim in enumerate(prims):
        material = doc["materials"][prim["material"]]
        extras = material.get("extras") or {}
        mode = sprite_mode(extras)
        attrs = prim.get("attributes", {})
        if mode:
            if extras.get("glow"):
                fail(mesh.get_name() + " slot " + str(index) + " is a sprite and a glow")
            for key in ("TEXCOORD_2", "TEXCOORD_3", "TEXCOORD_4", "TEXCOORD_5"):
                if key not in attrs:
                    fail(mesh.get_name() + " slot " + str(index) + " sprite has no " + key)
            needs_sprite = True
        elif extras.get("lightBlend"):
            want = quake_blend_name(material)
            if want == "opaque" or want == "sky":
                fail(mesh.get_name() + " slot " + str(index) + " lightBlend is opaque")
            if "TEXCOORD_1" not in attrs:
                fail(mesh.get_name() + " slot " + str(index) + " lightBlend has no lightmap uv")
            needs_blend = True
    if needs_sprite or needs_blend:
        channels = int(editor.get_num_uv_channels(mesh, 0))
        if needs_sprite and channels < 6:
            fail(mesh.get_name() + " sprite uv channels " + str(channels))
        if needs_blend and channels < 2:
            fail(mesh.get_name() + " lightBlend uv channels " + str(channels))
    sprites = 0
    blends = 0
    for index, prim in enumerate(prims):
        material = doc["materials"][prim["material"]]
        extras = material.get("extras") or {}
        mode = sprite_mode(extras)
        lit = bool(extras.get("lightBlend")) and not mode
        if not mode and not lit:
            continue
        iface = slots[index].get_editor_property("material_interface")
        if iface is None:
            fail(mesh.get_name() + " slot " + str(index) + " has no material")
        albedo = albedo_texture(iface)
        if albedo is None:
            fail(mesh.get_name() + " slot " + str(index) + " has no albedo")
        want = quake_blend_name(material)
        if mode:
            unreal.MaterialEditingLibrary.set_material_instance_parent(iface, sprite_parent)
            if not unreal.MaterialEditingLibrary.set_material_instance_texture_parameter_value(iface, "Albedo", albedo):
                fail(mesh.get_name() + " slot " + str(index) + " rejected sprite Albedo")
            if not unreal.MaterialEditingLibrary.set_material_instance_scalar_parameter_value(iface, "SpriteMode", float(mode)):
                fail(mesh.get_name() + " slot " + str(index) + " rejected SpriteMode")
            set_instance_blend(iface, "additive" if want == "additive" else want)
            unreal.MaterialEditingLibrary.update_material_instance(iface)
            got = iface.get_scalar_parameter_value("SpriteMode")
            if abs(float(got) - float(mode)) > 0.001:
                fail(mesh.get_name() + " slot " + str(index) + " SpriteMode is " + str(got))
            sprites += 1
        else:
            if light_tex is None:
                fail(mesh.get_name() + " slot " + str(index) + " lightBlend and no atlas")
            unreal.MaterialEditingLibrary.set_material_instance_parent(iface, blend_parent)
            if not unreal.MaterialEditingLibrary.set_material_instance_texture_parameter_value(iface, "Albedo", albedo):
                fail(mesh.get_name() + " slot " + str(index) + " rejected blend Albedo")
            if not unreal.MaterialEditingLibrary.set_material_instance_texture_parameter_value(iface, "Lightmap", light_tex):
                fail(mesh.get_name() + " slot " + str(index) + " rejected blend Lightmap")
            if not unreal.MaterialEditingLibrary.set_material_instance_scalar_parameter_value(iface, "LightScale", 4.0):
                fail(mesh.get_name() + " slot " + str(index) + " rejected blend LightScale")
            set_instance_blend(iface, want)
            unreal.MaterialEditingLibrary.update_material_instance(iface)
            scale = iface.get_scalar_parameter_value("LightScale")
            if abs(float(scale) - 4.0) > 0.001:
                fail(mesh.get_name() + " slot " + str(index) + " blend LightScale is " + str(scale))
            blends += 1
        if not unreal.EditorAssetLibrary.save_loaded_asset(iface):
            fail("could not save flare material on " + mesh.get_name())
    return sprites, blends


def doc_wants(doc, key):
    for material in doc.get("materials", []):
        extras = material.get("extras") or {}
        if key == "sprite":
            if sprite_mode(extras):
                return True
        elif extras.get(key):
            return True
    return False


def fail(text):
    unreal.log_error("ioq3 porter: " + text)
    print("IMPORT FAIL " + text)
    raise SystemExit(1)


def mesh_tris(doc, mesh):
    total = 0
    for prim in mesh.get("primitives", []):
        acc = doc["accessors"][prim["indices"]]
        total += int(acc["count"]) // 3
    return total


def accessor_bytes(doc, blob, index, fmt):
    acc = doc["accessors"][index]
    view = doc["bufferViews"][acc["bufferView"]]
    offset = int(view.get("byteOffset", 0)) + int(acc.get("byteOffset", 0))
    count = int(acc["count"])
    return struct.unpack_from("<" + (fmt * count), blob, offset)


def accept_tri_count(name, got, solid):
    # The area test and Unreal's weld do not use the same epsilon. q3dm3's
    # sky kept 742 of 744. q3dm18's world kept 3 triangles the area test
    # dropped. A Nanite fallback drops thousands, and that still fails.
    # A mesh under 200 triangles has no budget for this.
    delta = got - solid
    if delta == 0:
        return True
    if solid >= 200 and abs(delta) <= 8:
        print("IMPORT {0} kept {1} of {2} solid tris".format(name, got, solid))
        return True
    return False


def solid_tris(doc, blob, mesh):
    # The static mesh builder drops triangles with no area. Count the rest.
    kept = 0
    for prim in mesh.get("primitives", []):
        pos = accessor_bytes(doc, blob, prim["attributes"]["POSITION"], "fff")
        idx = accessor_bytes(doc, blob, prim["indices"], "I")
        for tri in range(0, len(idx), 3):
            a, b, c = idx[tri], idx[tri + 1], idx[tri + 2]
            if a == b or b == c or a == c:
                continue
            ax, ay, az = pos[a * 3:a * 3 + 3]
            bx, by, bz = pos[b * 3:b * 3 + 3]
            cx, cy, cz = pos[c * 3:c * 3 + 3]
            ux, uy, uz = bx - ax, by - ay, bz - az
            vx, vy, vz = cx - ax, cy - ay, cz - az
            cross = (uy * vz - uz * vy, uz * vx - ux * vz, ux * vy - uy * vx)
            if cross[0] * cross[0] + cross[1] * cross[1] + cross[2] * cross[2] < 1e-20:
                continue
            kept += 1
    return kept


def morph_target_count(doc):
    count = None
    for mesh in doc.get("meshes", []):
        for prim in mesh.get("primitives", []):
            n = len(prim.get("targets", []))
            if count is None:
                count = n
            elif n != count:
                fail("primitives disagree on morph target count")
    return 0 if count is None else count


def position_count(doc, mesh):
    total = 0
    for prim in mesh.get("primitives", []):
        acc = doc["accessors"][prim["attributes"]["POSITION"]]
        total += int(acc["count"])
    return total


def clear_dest(dest):
    # Reimport keeps material slots from the previous mesh. Nanite counts those
    # slots, so a mesh that used to have more sections stays over the 64 limit.
    # The asset registry can also miss files that are still in the folder, and
    # Interchange then skips the missing mesh. Remove the folder on disk.
    rel = dest[len("/Game/"):] if dest.startswith("/Game/") else dest
    disk = os.path.join(unreal.Paths.project_content_dir(), rel.replace("/", os.sep))
    if os.path.isdir(disk):
        shutil.rmtree(disk)
    registry = unreal.AssetRegistryHelpers.get_asset_registry()
    registry.scan_paths_synchronous([dest], True)
    leftover = unreal.EditorAssetLibrary.list_assets(dest, recursive=True, include_folder=False)
    if leftover:
        fail("could not clear " + dest)


def clear_meshes(dest):
    # A reimport keeps material slots from the mesh it replaces. Filter
    # shaders moved between the opaque mesh and the blend mesh, so the old
    # slot count no longer matches the glTF. Delete the meshes and leave the
    # picture level, which is the sibling umap, in place.
    doomed = []
    for path in unreal.EditorAssetLibrary.list_assets(dest, recursive=True, include_folder=False):
        asset = unreal.EditorAssetLibrary.load_asset(path)
        if isinstance(asset, unreal.StaticMesh):
            doomed.append(path)
    for path in doomed:
        if not unreal.EditorAssetLibrary.delete_asset(path):
            fail("could not replace mesh " + path)


def run_import(gltf, dest, clear=True):
    # Mesh-only keeps the picture level. clear_dest removes the map folder.
    # The umap is a sibling, but that folder also holds fog volumes the level
    # still points at, so mesh-only deletes only the static meshes.
    if clear:
        clear_dest(dest)
    else:
        clear_meshes(dest)
    disable_import_nanite()
    task = unreal.AssetImportTask()
    task.filename = gltf
    task.destination_path = dest
    task.automated = True
    task.replace_existing = True
    task.replace_existing_settings = True
    task.save = True
    unreal.AssetToolsHelpers.get_asset_tools().import_asset_tasks([task])


def replace_level(level, level_path):
    # new_level trusts the asset registry. A saved umap can be missing from
    # that registry, or still listed after the file is gone. Rescan first.
    # If the registry missed the file, remove the umap from disk and rescan.
    folder = level_path.rsplit("/", 1)[0]
    name = level_path.rsplit("/", 1)[1]
    registry = unreal.AssetRegistryHelpers.get_asset_registry()
    registry.scan_paths_synchronous([folder], True)
    if unreal.EditorAssetLibrary.does_asset_exist(level_path):
        if not unreal.EditorAssetLibrary.delete_asset(level_path):
            fail("could not replace " + level_path)
    content = unreal.Paths.project_content_dir()
    umap = os.path.join(content, "Porter", name + ".umap")
    if os.path.isfile(umap):
        os.remove(umap)
    registry.scan_paths_synchronous([folder], True)
    if not level.new_level(level_path):
        fail("could not create " + level_path)


QUAKE_TO_CM = 2.54
# The box sits inside the brush so it does not z-fight the walls.
FOG_INSET = 2.0


def read_fog_brushes(gltf):
    # The manifest already stores axial bounds in Quake units. UE's local
    # fog volume is a sphere and forces a uniform scale, so a flat brush
    # would become a ball the size of its long side. The box keeps the brush.
    side = os.path.splitext(gltf)[0] + ".txt"
    if not os.path.isfile(side):
        fail("manifest is missing")
    fogs = []
    seen = set()
    with open(side, "r", encoding="utf-8", errors="replace") as handle:
        for raw_line in handle:
            line = raw_line.strip()
            if not line.startswith("fog "):
                continue
            parts = line.split()
            # The header also says "fog brushes". Only numbered rows are volumes.
            if len(parts) < 2 or not parts[1].isdigit():
                continue
            if (len(parts) != 24 or parts[2] != "shader" or parts[4] != "brush"
                    or parts[10] != "mins" or parts[14] != "maxs"
                    or parts[18] != "color" or parts[22] != "depth"):
                fail("fog line is incomplete: " + line)
            try:
                index = int(parts[1])
                mins = (float(parts[11]), float(parts[12]), float(parts[13]))
                maxs = (float(parts[15]), float(parts[16]), float(parts[17]))
                color = (float(parts[19]), float(parts[20]), float(parts[21]))
                depth = float(parts[23])
            except ValueError:
                fail("fog line is incomplete: " + line)
            if index in seen:
                fail("fog index repeated " + str(index))
            seen.add(index)
            if depth <= 0.0:
                fail("fog " + str(index) + " depth is " + str(depth))
            for axis in range(3):
                if maxs[axis] <= mins[axis]:
                    fail("fog " + str(index) + " bounds are empty")
            fogs.append({
                "index": index,
                "shader": parts[3],
                "mins": mins,
                "maxs": maxs,
                "color": color,
                "depth": depth,
            })
    fogs.sort(key=lambda item: item["index"])
    return fogs


def fog_box(fog):
    # Quake X Y Z becomes UE X -Y Z, in centimeters. Inset each side.
    center = []
    size = []
    for axis in range(3):
        inset = FOG_INSET
        span = fog["maxs"][axis] - fog["mins"][axis]
        if span <= inset * 2.0 + 1.0:
            inset = 0.0
        lo = fog["mins"][axis] + inset
        hi = fog["maxs"][axis] - inset
        center.append((lo + hi) * 0.5)
        size.append(hi - lo)
    ue_center = (
        center[0] * QUAKE_TO_CM,
        -center[1] * QUAKE_TO_CM,
        center[2] * QUAKE_TO_CM,
    )
    ue_size = (size[0] * QUAKE_TO_CM, size[1] * QUAKE_TO_CM, size[2] * QUAKE_TO_CM)
    short = min(size)
    opacity = short / fog["depth"]
    if opacity < 0.08:
        opacity = 0.08
    if opacity > 0.55:
        opacity = 0.55
    return ue_center, ue_size, opacity


def make_fog_material(dest, fog, opacity):
    name = "fog{0}".format(fog["index"])
    tools = unreal.AssetToolsHelpers.get_asset_tools()
    mat = tools.create_asset(name, dest, unreal.Material, unreal.MaterialFactoryNew())
    if mat is None:
        fail("could not create " + name)
    mat.set_editor_property("blend_mode", unreal.BlendMode.BLEND_TRANSLUCENT)
    mat.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_UNLIT)
    mat.set_editor_property("two_sided", True)
    color = unreal.MaterialEditingLibrary.create_material_expression(
        mat, unreal.MaterialExpressionConstant3Vector, -380, -100)
    if color is None:
        fail("could not add a color to " + name)
    red, green, blue = fog["color"]
    color.set_editor_property("constant", unreal.LinearColor(red, green, blue, 1.0))
    if not unreal.MaterialEditingLibrary.connect_material_property(color, "", unreal.MaterialProperty.MP_EMISSIVE_COLOR):
        fail("could not connect color on " + name)
    alpha = unreal.MaterialEditingLibrary.create_material_expression(
        mat, unreal.MaterialExpressionConstant, -380, 80)
    if alpha is None:
        fail("could not add opacity to " + name)
    alpha.set_editor_property("r", opacity)
    if not unreal.MaterialEditingLibrary.connect_material_property(alpha, "", unreal.MaterialProperty.MP_OPACITY):
        fail("could not connect opacity on " + name)
    errors = unreal.MaterialEditingLibrary.recompile_material(mat)
    if errors:
        fail(name + " compile: " + "; ".join(str(item) for item in errors))
    blend = mat.get_editor_property("blend_mode")
    if blend != unreal.BlendMode.BLEND_TRANSLUCENT:
        fail(name + " blend is " + str(blend))
    if not bool(mat.get_editor_property("two_sided")):
        fail(name + " is one sided")
    if not unreal.EditorAssetLibrary.save_loaded_asset(mat):
        fail("could not save " + name)
    return mat


def spawn_fog_volumes(gltf, dest, actors):
    cube = unreal.EditorAssetLibrary.load_asset("/Engine/BasicShapes/Cube")
    if cube is None:
        fail("engine cube is missing")
    box = cube.get_bounding_box()
    base = (box.max.x - box.min.x, box.max.y - box.min.y, box.max.z - box.min.z)
    if base[0] < 1.0 or base[1] < 1.0 or base[2] < 1.0:
        fail("engine cube has no size")
    if abs(box.min.x + box.max.x) > 0.1 or abs(box.min.y + box.max.y) > 0.1 or abs(box.min.z + box.max.z) > 0.1:
        fail("engine cube is not centered")
    lines = []
    for fog in read_fog_brushes(gltf):
        center, size, opacity = fog_box(fog)
        mat = make_fog_material(dest, fog, opacity)
        actor = actors.spawn_actor_from_object(cube, unreal.Vector(center[0], center[1], center[2]))
        if actor is None:
            fail("could not spawn fog " + str(fog["index"]))
        label = "fog{0}".format(fog["index"])
        actor.set_actor_label(label)
        actor.set_actor_scale3d(unreal.Vector(size[0] / base[0], size[1] / base[1], size[2] / base[2]))
        component = actor.static_mesh_component
        component.set_mobility(unreal.ComponentMobility.STATIC)
        component.set_material(0, mat)
        component.set_collision_enabled(unreal.CollisionEnabled.NO_COLLISION)
        component.set_cast_shadow(False)
        got_loc = actor.get_actor_location()
        got_scale = actor.get_actor_scale3d()
        if (abs(got_loc.x - center[0]) > 0.05 or abs(got_loc.y - center[1]) > 0.05
                or abs(got_loc.z - center[2]) > 0.05):
            fail(label + " center is " + str(got_loc))
        if (abs(got_scale.x * base[0] - size[0]) > 0.05
                or abs(got_scale.y * base[1] - size[1]) > 0.05
                or abs(got_scale.z * base[2] - size[2]) > 0.05):
            fail(label + " size is wrong")
        got_mob = component.get_editor_property("mobility")
        if got_mob != unreal.ComponentMobility.STATIC:
            fail(label + " mobility is " + str(got_mob))
        mins = fog["mins"]
        maxs = fog["maxs"]
        color = fog["color"]
        lines.append(
            "fog {0} shader {1} mins {2:.4f} {3:.4f} {4:.4f} maxs {5:.4f} {6:.4f} {7:.4f} "
            "color {8:.6f} {9:.6f} {10:.6f} depth {11:.4f} opacity {12:.4f} "
            "center {13:.4f} {14:.4f} {15:.4f} size {16:.4f} {17:.4f} {18:.4f}".format(
                fog["index"], fog["shader"],
                mins[0], mins[1], mins[2], maxs[0], maxs[1], maxs[2],
                color[0], color[1], color[2], fog["depth"], opacity,
                center[0], center[1], center[2], size[0], size[1], size[2]))
    return lines


def read_map_lights(gltf):
    side = os.path.splitext(gltf)[0] + ".txt"
    if not os.path.isfile(side):
        fail("manifest is missing")
    lights = []
    with open(side, "r", encoding="utf-8", errors="replace") as handle:
        for raw_line in handle:
            line = raw_line.strip()
            if not line.startswith("light origin "):
                continue
            parts = line.split()
            if len(parts) < 9 or parts[5] != "light" or parts[7] != "color":
                fail("bad light row " + line)
            value = 300.0 if parts[6] == "-" else float(parts[6])
            if parts[8] == "-":
                color = (1.0, 1.0, 1.0)
            elif len(parts) == 11:
                color = (float(parts[8]), float(parts[9]), float(parts[10]))
            else:
                fail("bad light row " + line)
            lights.append({
                "origin": (float(parts[2]), float(parts[3]), float(parts[4])),
                "value": value,
                "color": color,
            })
    return lights


def spawn_map_lights(gltf, actors):
    # Quake light values are the radius in world units. The picture's dynamic
    # lights already use radius * 0.15, clamped. Map lights use the same shape
    # so a lamp reads as a lamp on the 0.45 emissive walls.
    lines = []
    for index, light in enumerate(read_map_lights(gltf)):
        ox, oy, oz = light["origin"]
        value = light["value"]
        if value < 1.0:
            value = 1.0
        radius = max(value, 80.0) * QUAKE_TO_CM
        intensity = value * 4.0
        if intensity < 40.0:
            intensity = 40.0
        if intensity > 2500.0:
            intensity = 2500.0
        # A light value around 40 sits on the column cap and clips it white.
        # Caps are the high ones. The lower band is a wall lamp and stays put.
        if 100.0 <= intensity <= 240.0:
            intensity *= 0.35
            if oz > 250.0:
                intensity *= 0.14
        loc = unreal.Vector(ox * QUAKE_TO_CM, -oy * QUAKE_TO_CM, oz * QUAKE_TO_CM)
        actor = actors.spawn_actor_from_class(unreal.PointLight, loc)
        if actor is None:
            fail("could not spawn light " + str(index))
        actor.set_actor_label("light{0}".format(index))
        comp = actor.get_component_by_class(unreal.PointLightComponent)
        if comp is None:
            fail("light " + str(index) + " has no point light")
        comp.set_mobility(unreal.ComponentMobility.STATIC)
        comp.set_editor_property("intensity", intensity)
        comp.set_editor_property("attenuation_radius", radius)
        comp.set_editor_property("cast_shadows", False)
        comp.set_editor_property("use_inverse_squared_falloff", False)
        comp.set_editor_property("light_falloff_exponent", 2.0)
        red, green, blue = light["color"]
        # Color(r, g, b) writes the first argument into blue. Set the fields by name.
        color = unreal.Color()
        color.set_editor_property("r", int(round(red * 255)))
        color.set_editor_property("g", int(round(green * 255)))
        color.set_editor_property("b", int(round(blue * 255)))
        color.set_editor_property("a", 255)
        comp.set_editor_property("light_color", color)
        got = actor.get_actor_location()
        if abs(got.x - loc.x) > 0.05 or abs(got.y - loc.y) > 0.05 or abs(got.z - loc.z) > 0.05:
            fail("light {0} center is {1}".format(index, got))
        lines.append("light {0} value {1:.0f} intensity {2:.0f} radius {3:.1f} at {4:.1f} {5:.1f} {6:.1f}".format(
            index, light["value"], intensity, radius, loc.x, loc.y, loc.z))
    return lines


def spawn_fill_light(actors):
    # Point lights use the Quake light value as their radius, so a lamp on the
    # ceiling lights the cap and misses the column shaft. One warm directional
    # is the hall fill the lightmap used to carry. It casts no shadows.
    actor = actors.spawn_actor_from_class(unreal.DirectionalLight, unreal.Vector(0.0, 0.0, 400.0))
    if actor is None:
        fail("could not spawn the fill light")
    actor.set_actor_label("ioq3_fill")
    comp = actor.get_component_by_class(unreal.DirectionalLightComponent)
    if comp is None:
        fail("fill light has no component")
    comp.set_mobility(unreal.ComponentMobility.MOVABLE)
    comp.set_editor_property("intensity", 8.5)
    comp.set_editor_property("cast_shadows", False)
    comp.set_editor_property("atmosphere_sun_light", False)
    color = unreal.Color()
    color.set_editor_property("r", 255)
    color.set_editor_property("g", 176)
    color.set_editor_property("b", 102)
    color.set_editor_property("a", 255)
    comp.set_editor_property("light_color", color)
    # Horizontal, toward quake +Y (picture -Y). A downward tilt was lighting
    # the floor and still missing the column shafts.
    actor.set_actor_rotation(unreal.MathLibrary.make_rot_from_x(unreal.Vector(0.0, -1.0, 0.0)), False)
    got = float(comp.get_editor_property("intensity"))
    if abs(got - 8.5) > 0.001:
        fail("fill light intensity is " + str(got))
    down = actors.spawn_actor_from_class(unreal.DirectionalLight, unreal.Vector(0.0, 0.0, 500.0))
    if down is None:
        fail("could not spawn the floor fill")
    down.set_actor_label("ioq3_fill_down")
    floor = down.get_component_by_class(unreal.DirectionalLightComponent)
    if floor is None:
        fail("floor fill has no component")
    floor.set_mobility(unreal.ComponentMobility.MOVABLE)
    floor.set_editor_property("intensity", 1.25)
    floor.set_editor_property("cast_shadows", False)
    floor.set_editor_property("atmosphere_sun_light", False)
    floor.set_editor_property("light_color", color)
    down.set_actor_rotation(unreal.MathLibrary.make_rot_from_x(unreal.Vector(0.0, -0.25, -1.0)), False)
    return "fill light intensity 8.5 plus floor fill 1.25"


def spawn_sky_light(actors):
    # A low real-time sky light is the fill Lumen bounces. Auto exposure is off,
    # so this stays dim next to the 0.45 wall emissive.
    actor = actors.spawn_actor_from_class(unreal.SkyLight, unreal.Vector(0.0, 0.0, 200.0))
    if actor is None:
        fail("could not spawn the sky light")
    actor.set_actor_label("sky_light")
    comp = actor.get_component_by_class(unreal.SkyLightComponent)
    if comp is None:
        fail("sky light has no component")
    comp.set_mobility(unreal.ComponentMobility.MOVABLE)
    comp.set_editor_property("intensity", 0.35)
    comp.set_editor_property("real_time_capture", True)
    comp.set_editor_property("cast_shadows", False)
    got = float(comp.get_editor_property("intensity"))
    if abs(got - 0.35) > 0.001:
        fail("sky light intensity is " + str(got))
    return "sky light intensity 0.35"


def read_bsp_crc(gltf):
    side = os.path.splitext(gltf)[0] + ".txt"
    if not os.path.isfile(side):
        fail("manifest is missing")
    with open(side, "r", encoding="utf-8", errors="replace") as handle:
        for raw_line in handle:
            line = raw_line.strip()
            if len(line) == 12 and line.startswith("crc ") and all(c in "0123456789abcdef" for c in line[4:]):
                return line[4:]
    fail("manifest has no bsp crc")


def stamp_level_crc(level_path, crc):
    # The picture loads this level only when the stored checksum matches the BSP.
    level_asset = unreal.EditorAssetLibrary.load_asset(level_path)
    if level_asset is None:
        fail("could not load " + level_path)
    tag = "ioq3.bsp_crc"
    unreal.EditorAssetLibrary.set_metadata_tag(level_asset, tag, crc)
    if not unreal.EditorAssetLibrary.save_loaded_asset(level_asset):
        fail("could not save checksum on " + level_path)
    got = str(unreal.EditorAssetLibrary.get_metadata_tag(level_asset, tag)).lower()
    if got != crc:
        fail("checksum tag is " + got)
    return tag


def write_report(gltf, stem, report):
    lines = ["IMPORT " + stem] + ["IMPORT " + line for line in report]
    text = "\n".join(lines) + "\n"
    print(text)
    unreal.log(text)
    out_path = os.path.splitext(gltf)[0] + ".import.txt"
    with open(out_path, "w", encoding="utf-8", newline="\n") as handle:
        handle.write(text)


def import_morph(gltf, stem, dest, level_path, doc, blob, ntargets):
    # UE 5.9 puts glTF morph targets on a skeletal mesh. Weights in the
    # file are 0, so the imported base pose is frame 0. Nanite stays off.
    expected = 0
    verts = 0
    for mesh in doc.get("meshes", []):
        weights = mesh.get("weights", [])
        if len(weights) != ntargets:
            fail(mesh.get("name", "mesh") + " weight count " + str(len(weights)))
        for weight in weights:
            if abs(float(weight)) > 1e-8:
                fail("morph weight is not 0")
        expected += solid_tris(doc, blob, mesh)
        verts += position_count(doc, mesh)

    run_import(gltf, dest)
    skels = []
    statics = []
    for path in unreal.EditorAssetLibrary.list_assets(dest, recursive=True, include_folder=False):
        asset = unreal.EditorAssetLibrary.load_asset(path)
        if isinstance(asset, unreal.SkeletalMesh):
            skels.append(asset)
        elif isinstance(asset, unreal.StaticMesh):
            statics.append(asset.get_name())
    if not skels:
        if statics:
            fail("morph glTF imported as a static mesh and dropped the targets: " + ", ".join(statics))
        fail("import produced no skeletal mesh")
    if len(skels) != 1:
        fail("import produced " + str(len(skels)) + " skeletal meshes")
    mesh = skels[0]
    editor = unreal.get_editor_subsystem(unreal.SkeletalMeshEditorSubsystem)
    if editor is None:
        fail("SkeletalMeshEditorSubsystem is missing")
    morphs = editor.list_morph_targets(mesh)
    if len(morphs) != ntargets:
        fail(mesh.get_name() + " morphs " + str(len(morphs)) + " gltf " + str(ntargets))
    # UE 5.9 Python renames ListLODs to list_lo_ds.
    lods = editor.list_lo_ds(mesh)
    if not lods:
        fail(mesh.get_name() + " has no LOD")
    tris = int(lods[0].get_editor_property("num_triangles"))
    lod_verts = int(lods[0].get_editor_property("num_vertices"))
    if tris != expected:
        fail(mesh.get_name() + " tris " + str(tris) + " solid " + str(expected))
    if not unreal.EditorAssetLibrary.save_loaded_asset(mesh):
        fail("could not save " + mesh.get_name())

    level = unreal.get_editor_subsystem(unreal.LevelEditorSubsystem)
    actors = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
    replace_level(level, level_path)
    actor = actors.spawn_actor_from_object(mesh, unreal.Vector(0.0, 0.0, 0.0))
    if actor is None:
        fail("could not spawn " + mesh.get_name())
    actor.set_actor_label(mesh.get_name())
    comps = actor.get_components_by_class(unreal.SkeletalMeshComponent)
    if not comps:
        fail("spawned actor has no skeletal mesh component")
    comps[0].set_mobility(unreal.ComponentMobility.MOVABLE)
    scale = actor.get_actor_scale3d()
    if abs(scale.x - 1.0) > 0.001 or abs(scale.y - 1.0) > 0.001 or abs(scale.z - 1.0) > 0.001:
        fail(mesh.get_name() + " scale is not 1")
    got = comps[0].get_editor_property("mobility")
    if got != unreal.ComponentMobility.MOVABLE:
        fail(mesh.get_name() + " mobility is " + str(got))
    if not level.save_current_level():
        fail("could not save " + level_path)
    write_report(gltf, stem, [
        "mesh {0} class skeletal verts {1} tris {2} morphs {3} nanite 0".format(
            mesh.get_name(), lod_verts, tris, len(morphs)),
        "base pose is frame 0",
        "actor {0} mobility movable scale 1".format(mesh.get_name()),
        "gltf verts {0}".format(verts),
    ])


def disable_import_nanite():
    # UE 5.9 turns Nanite on for every imported mesh and then stores a reduced
    # fallback as LOD 0. Blend meshes must stay full-resolution, so the glTF
    # stack imports with Nanite off. Opaque meshes enable it after the count.
    asset = unreal.load_asset("/Interchange/Pipelines/DefaultGLTFAssetsPipeline")
    if asset is None:
        fail("DefaultGLTFAssetsPipeline is missing")
    pipeline = asset
    if hasattr(asset, "generated_class") and asset.generated_class:
        pipeline = unreal.get_default_object(asset.generated_class)
    mesh_pipe = pipeline.get_editor_property("mesh_pipeline")
    if mesh_pipe is None:
        fail("glTF mesh pipeline is missing")
    mesh_pipe.set_editor_property("build_nanite", False)
    print("IMPORT nanite off during glTF import")


def uniquify_material_names(doc):
    # Interchange keeps one slot per material name. Two shaders can share a
    # path and differ by a pulse. q3dm18 names proto_lightred twice. The
    # second slot disappears and every later surface takes the wrong material.
    used = set()
    renamed = 0
    for mat in doc.get("materials", []):
        base = mat.get("name") or "mat"
        name = base
        n = 2
        while re.sub(r"[^A-Za-z0-9_]", "_", name) in used:
            name = base + "_" + str(n)
            n += 1
        if name != base:
            mat["name"] = name
            renamed += 1
        used.add(re.sub(r"[^A-Za-z0-9_]", "_", name))
    return renamed


def main():
    gltf = os.environ.get("IOQ3_PORTER_GLTF", "")
    if not gltf or not os.path.isfile(gltf):
        fail("IOQ3_PORTER_GLTF is missing")
    stem = os.path.splitext(os.path.basename(gltf))[0]
    dest = "/Game/Porter/" + stem
    level_path = "/Game/Porter/" + stem + "_picture"

    with open(gltf, "r", encoding="utf-8") as handle:
        doc = json.load(handle)
    bin_path = os.path.splitext(gltf)[0] + ".bin"
    with open(bin_path, "rb") as handle:
        blob = handle.read()
    ntargets = morph_target_count(doc)
    if ntargets > 0:
        import_morph(gltf, stem, dest, level_path, doc, blob, ntargets)
        return

    expected = {}
    raw = {}
    prims = {}
    gltf_by_name = {}
    for mesh in doc.get("meshes", []):
        raw[mesh["name"]] = mesh_tris(doc, mesh)
        expected[mesh["name"]] = solid_tris(doc, blob, mesh)
        prims[mesh["name"]] = len(mesh.get("primitives", []))
        gltf_by_name[mesh["name"]] = mesh
    if "model0" not in expected and "model0_blend" not in expected:
        fail("glTF has no model0 mesh")
    if stem in KNOWN_MESHES:
        known = KNOWN_MESHES[stem]
        if set(expected) != set(known):
            fail("mesh names " + ", ".join(sorted(expected)) + " expected " + ", ".join(sorted(known)))
        for name, count in known.items():
            if expected[name] != count:
                fail(name + " solid " + str(expected[name]) + " expected " + str(count))
    image_count = len(doc.get("images", []))

    renamed = uniquify_material_names(doc)
    if renamed:
        with open(gltf, "w", encoding="utf-8", newline="\n") as handle:
            json.dump(doc, handle)
        print("IMPORT renamed " + str(renamed) + " material names")

    ensure_picture_materials()
    run_import(gltf, dest, clear=os.environ.get("IOQ3_PORTER_MESH_ONLY") != "1")

    paths = unreal.EditorAssetLibrary.list_assets(dest, recursive=True, include_folder=False)
    found = {}
    texture_count = 0
    for path in paths:
        asset = unreal.EditorAssetLibrary.load_asset(path)
        if isinstance(asset, unreal.Texture2D):
            texture_count += 1
            continue
        if not isinstance(asset, unreal.StaticMesh):
            continue
        found[asset.get_name()] = asset
    if os.environ.get("IOQ3_PORTER_MESH_ONLY") == "1":
        if texture_count < image_count:
            fail("albedo images " + str(texture_count) + " gltf " + str(image_count))
    elif texture_count != image_count:
        fail("albedo images " + str(texture_count) + " gltf " + str(image_count))
    missing = [name for name in expected if name not in found]
    # A one-mesh glTF comes back named after the file. test_bigbox is that box.
    if missing and len(expected) == 1 and list(found.keys()) == [stem]:
        only = next(iter(expected))
        asset = found.pop(stem)
        source = asset.get_path_name()
        folder = source.split(".")[0].rsplit("/", 1)[0]
        dest_mesh = folder + "/" + only
        if not unreal.EditorAssetLibrary.rename_asset(source, dest_mesh):
            fail("could not rename " + stem + " to " + only)
        renamed_mesh = unreal.EditorAssetLibrary.load_asset(dest_mesh)
        if renamed_mesh is None:
            fail("renamed mesh " + only + " did not load")
        found[only] = renamed_mesh
        missing = [name for name in expected if name not in found]
        print("IMPORT renamed mesh " + stem + " to " + only)
    if missing:
        fail("import missed " + ", ".join(missing) + " saw " + ", ".join(sorted(found)))

    editor = unreal.get_editor_subsystem(unreal.StaticMeshEditorSubsystem)
    if editor is None:
        fail("StaticMeshEditorSubsystem is missing")
    light_tex = find_lightmap_texture(dest)
    wants_light = any("lightmap" in (image.get("uri") or "").lower() for image in doc.get("images", []))
    if wants_light and light_tex is None:
        fail("glTF names a lightmap and the import has none")
    if light_tex is not None:
        prepare_lightmap_texture(light_tex)
    light_parent = lightmap_parent() if light_tex is not None else None
    report = []
    light_slots = 0
    sprite_slots = 0
    blend_lit_slots = 0
    glow_stats = {"n": 0, "cache": {}}
    wants_glow = any((material.get("extras") or {}).get("glow") for material in doc.get("materials", []))
    glow_mat = glow_parent() if wants_glow else None
    for name in sorted(expected):
        mesh = found[name]
        blend = name.endswith("_blend") or name == "sky"
        # Count the imported LOD before this script enables Nanite.
        tris = int(mesh.get_num_triangles(0))
        pre = editor.get_nanite_settings(mesh)
        print("IMPORT pre {0} tris {1} nanite {2} nanite_tris {3}".format(
            name, tris, 1 if pre.get_editor_property("enabled") else 0,
            int(mesh.get_num_nanite_triangles())))
        if not accept_tri_count(name, tris, expected[name]):
            fail(name + " tris " + str(tris) + " solid " + str(expected[name]) + " gltf " + str(raw[name]))
        slots = mesh.get_editor_property("static_materials")
        if len(slots) != prims[name]:
            fail(name + " materials " + str(len(slots)) + " primitives " + str(prims[name]))
        blend_counts = apply_quake_blend(mesh, gltf_by_name[name], doc)
        light_slots += apply_lightmaps(mesh, gltf_by_name[name], doc, light_parent, light_tex, glow_mat, glow_stats)
        got_sprites, got_blends = apply_flare_and_blend(mesh, gltf_by_name[name], doc, light_tex, editor)
        sprite_slots += got_sprites
        blend_lit_slots += got_blends
        # Enabling Nanite replaces LOD 0 with a few-thousand-triangle fallback.
        # That fallback is what the picture draws, and it pulls the compiled
        # statues apart. Leave Nanite off so LOD 0 stays the full BSP mesh.
        settings = editor.get_nanite_settings(mesh)
        settings.set_editor_property("enabled", False)
        editor.set_nanite_settings(mesh, settings, True)
        settings = editor.get_nanite_settings(mesh)
        enabled = bool(settings.get_editor_property("enabled"))
        nanite_tris = int(mesh.get_num_nanite_triangles())
        tris = int(mesh.get_num_triangles(0))
        if enabled or nanite_tris != 0:
            fail(name + " nanite stayed on")
        if not accept_tri_count(name, tris, expected[name]):
            fail(name + " tris after build " + str(tris) + " solid " + str(expected[name]))
        if not unreal.EditorAssetLibrary.save_loaded_asset(mesh):
            fail("could not save " + name)
        report.append("mesh {0} tris {1} nanite {2} nanite_tris {3} materials {4} translucent {5} additive {6} sky {7}".format(
            name, tris, 1 if enabled else 0, nanite_tris, prims[name],
            blend_counts["translucent"], blend_counts["additive"], blend_counts["sky"]))
    report.append("albedo images {0} materials {1}".format(texture_count, sum(prims.values())))
    if light_tex is not None:
        report.append("lightmap {0} slots {1} scale 4".format(light_tex.get_name(), light_slots))
        if light_slots < 1:
            fail("lightmap texture imported and no opaque slot uses it")
    if wants_glow:
        report.append("glow slots {0}".format(glow_stats["n"]))
        if glow_stats["n"] < 1:
            fail("glTF names a glow and no slot uses it")
    if doc_wants(doc, "sprite"):
        report.append("sprite slots {0}".format(sprite_slots))
        if sprite_slots < 1:
            fail("glTF names a sprite and no slot uses it")
    if doc_wants(doc, "lightBlend"):
        report.append("lightblend slots {0}".format(blend_lit_slots))
        if blend_lit_slots < 1:
            fail("glTF names a lit blend and no slot uses it")
    if os.environ.get("IOQ3_PORTER_MESH_ONLY") == "1":
        report.append("mesh only, picture level left in place")
        write_report(gltf, stem, report)
        return

    level = unreal.get_editor_subsystem(unreal.LevelEditorSubsystem)
    actors = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
    replace_level(level, level_path)
    name_re = re.compile(r"^model(\d+)(?:_(\d+))?(_blend)?$")
    for name in sorted(expected):
        if name == "sky":
            model_index = 0
        else:
            match = name_re.match(name)
            if not match:
                fail("unexpected mesh name " + name)
            model_index = int(match.group(1))
        actor = actors.spawn_actor_from_object(found[name], unreal.Vector(0.0, 0.0, 0.0))
        if actor is None:
            fail("could not spawn " + name)
        actor.set_actor_label(name)
        if model_index != 0 and name != "sky":
            # The live picture draws movers itself. This copy would sit on top.
            actor.tags.append("ioq3.inline")
        component = actor.static_mesh_component
        mobility = unreal.ComponentMobility.STATIC if model_index == 0 else unreal.ComponentMobility.MOVABLE
        component.set_mobility(mobility)
        scale = actor.get_actor_scale3d()
        if abs(scale.x - 1.0) > 0.001 or abs(scale.y - 1.0) > 0.001 or abs(scale.z - 1.0) > 0.001:
            fail(name + " scale is not 1")
        got = component.get_editor_property("mobility")
        if got != mobility:
            fail(name + " mobility is " + str(got))
        report.append("actor {0} mobility {1} scale 1".format(name, "static" if model_index == 0 else "movable"))

    fog_lines = spawn_fog_volumes(gltf, dest, actors)
    report.append("fog volumes " + str(len(fog_lines)))
    report.extend(fog_lines)
    light_lines = spawn_map_lights(gltf, actors)
    report.append("map lights " + str(len(light_lines)))
    report.append("opaque emissive 0.45")
    report.extend(light_lines)
    report.append(spawn_sky_light(actors))
    report.append(spawn_fill_light(actors))

    if not level.save_current_level():
        fail("could not save " + level_path)

    crc = read_bsp_crc(gltf)
    stamp_level_crc(level_path, crc)
    report.append("bsp crc " + crc)

    write_report(gltf, stem, report)


if __name__ == "__main__":
    main()
