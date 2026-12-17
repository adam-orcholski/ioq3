# Parent materials for the packaged picture. The game assigns textures and
# colors on instances. These graphs match the materials SpikeReceiver used
# to build in the editor.

import unreal


DEST = "/Game/Spike"


def fail(text):
    print("IMPORT FAIL " + text)
    raise SystemExit(1)


def expr(mat, cls, x, y):
    node = unreal.MaterialEditingLibrary.create_material_expression(mat, cls, x, y)
    if node is None:
        fail(mat.get_name() + " could not add " + str(cls))
    return node


def link(src, src_out, dst, dst_in):
    if not unreal.MaterialEditingLibrary.connect_material_expressions(src, src_out, dst, dst_in):
        fail("could not connect " + src_out + " to " + dst_in)


def plug(node, out, prop):
    if not unreal.MaterialEditingLibrary.connect_material_property(node, out, prop):
        fail("could not connect to " + str(prop))


def white_texture():
    tex = unreal.EditorAssetLibrary.load_asset("/Engine/EngineResources/WhiteSquareTexture")
    if tex is None:
        fail("WhiteSquareTexture is missing")
    return tex


def write_white_png(path):
    # A 4x4 white RGB PNG. The lightmap sampler is linear, and the engine
    # white square is sRGB, so it cannot be the default on that node.
    import struct
    import zlib

    def chunk(tag, data):
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)

    raw = b"".join(b"\x00" + (b"\xff\xff\xff" * 4) for _ in range(4))
    ihdr = struct.pack(">IIBBBBB", 4, 4, 8, 2, 0, 0, 0)
    png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr) + chunk(b"IDAT", zlib.compress(raw)) + chunk(b"IEND", b"")
    with open(path, "wb") as handle:
        handle.write(png)


def linear_white():
    # Placeholder only. Each opaque slot overrides Lightmap with the atlas.
    # sRGB off and vector-displacement compression match that atlas, which is
    # what lets the Linear Color sampler compile.
    import os
    import tempfile

    name = "T_Q3LightWhite"
    path = DEST + "/" + name
    tex = unreal.EditorAssetLibrary.load_asset(path) if unreal.EditorAssetLibrary.does_asset_exist(path) else None
    if tex is None:
        folder = os.path.join(tempfile.gettempdir(), "ioq3-spike")
        os.makedirs(folder, exist_ok=True)
        png = os.path.join(folder, name + ".png")
        write_white_png(png)
        task = unreal.AssetImportTask()
        task.filename = png
        task.destination_path = DEST
        task.destination_name = name
        task.automated = True
        task.save = True
        task.replace_existing = True
        unreal.AssetToolsHelpers.get_asset_tools().import_asset_tasks([task])
        tex = unreal.EditorAssetLibrary.load_asset(path)
        if tex is None:
            fail("could not import " + name)
    tex.set_editor_property("srgb", False)
    tex.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_VECTOR_DISPLACEMENTMAP)
    tex.set_editor_property("mip_gen_settings", unreal.TextureMipGenSettings.TMGS_NO_MIPMAPS)
    if not unreal.EditorAssetLibrary.save_loaded_asset(tex):
        fail("could not save " + name)
    if bool(tex.get_editor_property("srgb")):
        fail(name + " stayed sRGB")
    return tex


def new_material(name):
    path = DEST + "/" + name
    if unreal.EditorAssetLibrary.does_asset_exist(path):
        if not unreal.EditorAssetLibrary.delete_asset(path):
            fail("could not replace " + path)
    unreal.EditorAssetLibrary.make_directory(DEST)
    mat = unreal.AssetToolsHelpers.get_asset_tools().create_asset(
        name, DEST, unreal.Material, unreal.MaterialFactoryNew())
    if mat is None:
        fail("could not create " + name)
    return mat


def finish(mat):
    errors = unreal.MaterialEditingLibrary.recompile_material(mat)
    if errors:
        fail(mat.get_name() + " compile: " + "; ".join(str(item) for item in errors))
    if not unreal.EditorAssetLibrary.save_loaded_asset(mat):
        fail("could not save " + mat.get_name())
    print("IMPORT material " + mat.get_name())


def set_surface(mat, blend, shading, disable_depth):
    mat.set_editor_property("blend_mode", blend)
    mat.set_editor_property("shading_model", shading)
    mat.set_editor_property("two_sided", True)
    mat.set_editor_property("disable_depth_test", disable_depth)


def const1(mat, value, x, y):
    node = expr(mat, unreal.MaterialExpressionConstant, x, y)
    node.set_editor_property("r", value)
    return node


def color_param(mat, x, y):
    node = expr(mat, unreal.MaterialExpressionVectorParameter, x, y)
    node.set_editor_property("parameter_name", "Color")
    node.set_editor_property("default_value", unreal.LinearColor(1.0, 1.0, 1.0, 1.0))
    return node


def albedo(mat, linear, x, y):
    node = expr(mat, unreal.MaterialExpressionTextureSampleParameter2D, x, y)
    node.set_editor_property("parameter_name", "Albedo")
    kind = unreal.MaterialSamplerType.SAMPLERTYPE_LINEAR_COLOR if linear else unreal.MaterialSamplerType.SAMPLERTYPE_COLOR
    node.set_editor_property("sampler_type", kind)
    node.set_editor_property("texture", white_texture())
    return node


def lit_tail(mat, color_node):
    rough = const1(mat, 1.0, -200, 160)
    spec = const1(mat, 0.0, -200, 280)
    plug(color_node, "", unreal.MaterialProperty.MP_BASE_COLOR)
    plug(color_node, "", unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    plug(rough, "", unreal.MaterialProperty.MP_ROUGHNESS)
    plug(spec, "", unreal.MaterialProperty.MP_SPECULAR)


def channel(mat, src, which, x, y):
    node = expr(mat, unreal.MaterialExpressionComponentMask, x, y)
    node.set_editor_property("r", which == "R")
    node.set_editor_property("g", which == "G")
    node.set_editor_property("b", which == "B")
    node.set_editor_property("a", which == "A")
    link(src, "", node, "Input")
    return node


def maximum(mat, a, b, x, y):
    node = expr(mat, unreal.MaterialExpressionMax, x, y)
    link(a, "", node, "A")
    link(b, "", node, "B")
    return node


def make_q3_lightmap():
    # OpenGL 2 multiplies albedo by the shifted lightmap, then by one overbright
    # bit (2). The picture's filmic output of that product is about another 2,
    # so LightScale is 4. TEXCOORD_1 is the atlas. Base color stays the albedo
    # so a rocket light still adds. Static fills are turned off when this parent
    # is on the mesh, or the bake would be lit twice.
    mat = new_material("M_Q3Lightmap")
    set_surface(mat, unreal.BlendMode.BLEND_OPAQUE, unreal.MaterialShadingModel.MSM_DEFAULT_LIT, False)
    # World faces are one-sided. set_surface turns two-sided on for effects.
    mat.set_editor_property("two_sided", False)
    albedo = expr(mat, unreal.MaterialExpressionTextureSampleParameter2D, -820, -120)
    albedo.set_editor_property("parameter_name", "Albedo")
    albedo.set_editor_property("texture", white_texture())
    light = expr(mat, unreal.MaterialExpressionTextureSampleParameter2D, -820, 160)
    light.set_editor_property("parameter_name", "Lightmap")
    light.set_editor_property("texture", linear_white())
    light.set_editor_property("sampler_type", unreal.MaterialSamplerType.SAMPLERTYPE_LINEAR_COLOR)
    uv = expr(mat, unreal.MaterialExpressionTextureCoordinate, -1040, 360)
    uv.set_editor_property("coordinate_index", 1)
    link(uv, "", light, "Coordinates")
    scale = expr(mat, unreal.MaterialExpressionScalarParameter, -820, 460)
    scale.set_editor_property("parameter_name", "LightScale")
    scale.set_editor_property("default_value", 4.0)
    tint = expr(mat, unreal.MaterialExpressionMultiply, -460, 40)
    link(albedo, "", tint, "A")
    link(light, "", tint, "B")
    emit = expr(mat, unreal.MaterialExpressionMultiply, -220, 40)
    link(tint, "", emit, "A")
    link(scale, "", emit, "B")
    plug(dbuffer_tint(mat, emit, 40, 40), "", unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    plug(albedo, "", unreal.MaterialProperty.MP_BASE_COLOR)
    plug(const1(mat, 1.0, -220, 240), "", unreal.MaterialProperty.MP_ROUGHNESS)
    plug(const1(mat, 0.0, -220, 320), "", unreal.MaterialProperty.MP_SPECULAR)
    plug(const1(mat, 0.0, -220, 400), "", unreal.MaterialProperty.MP_METALLIC)
    finish(mat)


def make_q3_vertex_lit():
    # A BSP surface with no lightmap page is rgbGen exactVertex: albedo times
    # the draw-vert byte. glTF import runs that byte through sRGBToLinear and
    # the mesh build encodes it back, so VertexColor is the curve, not the
    # byte. Undo the curve, then shift one bit and apply LightScale 4, the
    # same exposure as the lightmap atlas. Side facets of a baked model are
    # darker than the front.
    path = DEST + "/M_Q3VertexLit"
    if unreal.EditorAssetLibrary.does_asset_exist(path):
        mat = unreal.EditorAssetLibrary.load_asset(path)
        unreal.MaterialEditingLibrary.delete_all_material_expressions(mat)
    else:
        mat = new_material("M_Q3VertexLit")
    set_surface(mat, unreal.BlendMode.BLEND_OPAQUE, unreal.MaterialShadingModel.MSM_DEFAULT_LIT, False)
    mat.set_editor_property("two_sided", False)
    albedo_node = albedo(mat, False, -980, -120)
    vert = expr(mat, unreal.MaterialExpressionVertexColor, -1180, 160)
    red = channel(mat, vert, "R", -980, 40)
    green = channel(mat, vert, "G", -980, 160)
    blue = channel(mat, vert, "B", -980, 280)
    byte = custom_node(
        mat,
        unreal.CustomMaterialOutputType.CMOT_FLOAT3,
        "float r = (R <= 0.0031308) ? R * 12.92 : 1.055 * pow(max(R, 0.0), 0.4166667) - 0.055;\n"
        "float g = (G <= 0.0031308) ? G * 12.92 : 1.055 * pow(max(G, 0.0), 0.4166667) - 0.055;\n"
        "float b = (B <= 0.0031308) ? B * 12.92 : 1.055 * pow(max(B, 0.0), 0.4166667) - 0.055;\n"
        "return float3(r, g, b);\n",
        ("R", "G", "B"),
        -760,
        160,
    )
    link(red, "", byte, "R")
    link(green, "", byte, "G")
    link(blue, "", byte, "B")
    doubled = expr(mat, unreal.MaterialExpressionMultiply, -520, 160)
    link(byte, "", doubled, "A")
    link(const1(mat, 2.0, -760, 420), "", doubled, "B")
    peak = maximum(
        mat,
        maximum(mat, channel(mat, doubled, "R", -520, 80), channel(mat, doubled, "G", -520, 200), -360, 120),
        maximum(mat, channel(mat, doubled, "B", -520, 320), const1(mat, 1.0, -520, 440), -360, 360),
        -200,
        240,
    )
    shifted = expr(mat, unreal.MaterialExpressionDivide, -40, 160)
    link(doubled, "", shifted, "A")
    link(peak, "", shifted, "B")
    scale = scalar_param(mat, "LightScale", 4.0, -980, 520)
    tint = expr(mat, unreal.MaterialExpressionMultiply, -280, 40)
    link(albedo_node, "", tint, "A")
    link(shifted, "", tint, "B")
    emit = expr(mat, unreal.MaterialExpressionMultiply, -80, 40)
    link(tint, "", emit, "A")
    link(scale, "", emit, "B")
    # A fullbright portal is vertex-lit and still has an additive pulse.
    # GlowAmount stays 0, so a surface with no pulse is unchanged.
    time = expr(mat, unreal.MaterialExpressionTime, -1180, 700)
    uv = expr(mat, unreal.MaterialExpressionTextureCoordinate, -1180, 840)
    stretch = scalar_param(mat, "Stretch", 0.0, -1180, 1000)
    stretch_base = scalar_param(mat, "StretchBase", 0.0, -1180, 1120)
    stretch_amp = scalar_param(mat, "StretchAmp", 0.0, -1180, 1240)
    stretch_phase = scalar_param(mat, "StretchPhase", 0.0, -1180, 1360)
    stretch_freq = scalar_param(mat, "StretchFreq", 0.0, -1180, 1480)
    scale_s = scalar_param(mat, "ScaleS", 1.0, -980, 1000)
    scale_t = scalar_param(mat, "ScaleT", 1.0, -980, 1120)
    scroll_s = scalar_param(mat, "ScrollS", 0.0, -980, 1240)
    scroll_t = scalar_param(mat, "ScrollT", 0.0, -980, 1360)
    moved = custom_node(
        mat,
        unreal.CustomMaterialOutputType.CMOT_FLOAT2,
        "float2 uv = UV;\n"
        "if (Stretch > 0.5) {\n"
        "    float turns = frac(StretchPhase + Time * StretchFreq);\n"
        "    float s = 0.0;\n"
        "    if (Stretch < 1.5) s = sin(turns * 6.28318530718);\n"
        "    else if (Stretch < 2.5) s = (turns < 0.5) ? 1.0 : -1.0;\n"
        "    else if (Stretch < 3.5) {\n"
        "        if (turns < 0.25) s = turns / 0.25;\n"
        "        else if (turns < 0.5) s = 1.0 - (turns - 0.25) / 0.25;\n"
        "        else if (turns < 0.75) s = -(turns - 0.5) / 0.25;\n"
        "        else s = -1.0 + (turns - 0.75) / 0.25;\n"
        "    } else if (Stretch < 4.5) s = turns;\n"
        "    else if (Stretch < 5.5) s = 1.0 - turns;\n"
        "    float w = StretchBase + s * StretchAmp;\n"
        "    if (abs(w) < 0.001) w = (w < 0.0) ? -0.001 : 0.001;\n"
        "    float p = 1.0 / w;\n"
        "    uv = (uv - 0.5) * p + 0.5;\n"
        "}\n"
        "uv *= float2(ScaleS, ScaleT);\n"
        "uv += float2(frac(ScrollS * Time), frac(ScrollT * Time));\n"
        "return uv;\n",
        ("UV", "Time", "Stretch", "StretchBase", "StretchAmp", "StretchPhase", "StretchFreq", "ScaleS", "ScaleT", "ScrollS", "ScrollT"),
        -620,
        860,
    )
    link(uv, "", moved, "UV")
    link(time, "", moved, "Time")
    link(stretch, "", moved, "Stretch")
    link(stretch_base, "", moved, "StretchBase")
    link(stretch_amp, "", moved, "StretchAmp")
    link(stretch_phase, "", moved, "StretchPhase")
    link(stretch_freq, "", moved, "StretchFreq")
    link(scale_s, "", moved, "ScaleS")
    link(scale_t, "", moved, "ScaleT")
    link(scroll_s, "", moved, "ScrollS")
    link(scroll_t, "", moved, "ScrollT")
    glow = expr(mat, unreal.MaterialExpressionTextureSampleParameter2D, -280, 780)
    glow.set_editor_property("parameter_name", "Glow")
    glow.set_editor_property("texture", white_texture())
    link(moved, "", glow, "Coordinates")
    wave = scalar_param(mat, "Wave", 0.0, -280, 1060)
    wave_base = scalar_param(mat, "WaveBase", 0.0, -280, 1180)
    wave_amp = scalar_param(mat, "WaveAmp", 0.0, -280, 1300)
    wave_phase = scalar_param(mat, "WavePhase", 0.0, -280, 1420)
    wave_freq = scalar_param(mat, "WaveFreq", 0.0, -280, 1540)
    level = custom_node(
        mat,
        unreal.CustomMaterialOutputType.CMOT_FLOAT1,
        "if (Wave < 0.5) return 1.0;\n"
        "float turns = frac(WavePhase + Time * WaveFreq);\n"
        "float s = 0.0;\n"
        "if (Wave < 1.5) s = sin(turns * 6.28318530718);\n"
        "else if (Wave < 2.5) s = (turns < 0.5) ? 1.0 : -1.0;\n"
        "else if (Wave < 3.5) {\n"
        "    if (turns < 0.25) s = turns / 0.25;\n"
        "    else if (turns < 0.5) s = 1.0 - (turns - 0.25) / 0.25;\n"
        "    else if (turns < 0.75) s = -(turns - 0.5) / 0.25;\n"
        "    else s = -1.0 + (turns - 0.75) / 0.25;\n"
        "} else if (Wave < 4.5) s = turns;\n"
        "else if (Wave < 5.5) s = 1.0 - turns;\n"
        "else return 1.0;\n"
        "return saturate((WaveBase + s * WaveAmp) * 0.5);\n",
        ("Time", "Wave", "WaveBase", "WaveAmp", "WavePhase", "WaveFreq"),
        40,
        1060,
    )
    link(time, "", level, "Time")
    link(wave, "", level, "Wave")
    link(wave_base, "", level, "WaveBase")
    link(wave_amp, "", level, "WaveAmp")
    link(wave_phase, "", level, "WavePhase")
    link(wave_freq, "", level, "WaveFreq")
    glow_rgb = expr(mat, unreal.MaterialExpressionComponentMask, 40, 800)
    glow_rgb.set_editor_property("r", True)
    glow_rgb.set_editor_property("g", True)
    glow_rgb.set_editor_property("b", True)
    glow_rgb.set_editor_property("a", False)
    link(glow, "", glow_rgb, "Input")
    pulsed = expr(mat, unreal.MaterialExpressionMultiply, 260, 840)
    link(glow_rgb, "", pulsed, "A")
    link(level, "", pulsed, "B")
    amount = scalar_param(mat, "GlowAmount", 0.0, 260, 1060)
    pulse = expr(mat, unreal.MaterialExpressionMultiply, 480, 840)
    link(pulsed, "", pulse, "A")
    link(amount, "", pulse, "B")
    summed = expr(mat, unreal.MaterialExpressionAdd, 700, 200)
    link(emit, "", summed, "A")
    link(pulse, "", summed, "B")
    plug(dbuffer_tint(mat, summed, 900, 200), "", unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    plug(albedo_node, "", unreal.MaterialProperty.MP_BASE_COLOR)
    plug(const1(mat, 1.0, -80, 240), "", unreal.MaterialProperty.MP_ROUGHNESS)
    plug(const1(mat, 0.0, -80, 320), "", unreal.MaterialProperty.MP_SPECULAR)
    plug(const1(mat, 0.0, -80, 400), "", unreal.MaterialProperty.MP_METALLIC)
    finish(mat)


def make_q3_glow():
    # The last additive stage of a lightmapped shader. Albedo times the atlas,
    # plus that one map. A wave is Quake's table times identityLight 0.5.
    # Stretch, scale, then scroll match the stage order these shaders use.
    # GlowAmount stays 0 until the importer wires a real pulse.
    mat = new_material("M_Q3Glow")
    set_surface(mat, unreal.BlendMode.BLEND_OPAQUE, unreal.MaterialShadingModel.MSM_DEFAULT_LIT, False)
    mat.set_editor_property("two_sided", False)
    albedo = expr(mat, unreal.MaterialExpressionTextureSampleParameter2D, -1400, -200)
    albedo.set_editor_property("parameter_name", "Albedo")
    albedo.set_editor_property("texture", white_texture())
    light = expr(mat, unreal.MaterialExpressionTextureSampleParameter2D, -1400, 80)
    light.set_editor_property("parameter_name", "Lightmap")
    light.set_editor_property("texture", linear_white())
    light.set_editor_property("sampler_type", unreal.MaterialSamplerType.SAMPLERTYPE_LINEAR_COLOR)
    light_uv = expr(mat, unreal.MaterialExpressionTextureCoordinate, -1640, 280)
    light_uv.set_editor_property("coordinate_index", 1)
    link(light_uv, "", light, "Coordinates")
    scale = scalar_param(mat, "LightScale", 4.0, -1400, 420)
    tint = expr(mat, unreal.MaterialExpressionMultiply, -1040, -40)
    link(albedo, "", tint, "A")
    link(light, "", tint, "B")
    lit = expr(mat, unreal.MaterialExpressionMultiply, -820, -40)
    link(tint, "", lit, "A")
    link(scale, "", lit, "B")
    time = expr(mat, unreal.MaterialExpressionTime, -1640, 620)
    uv = expr(mat, unreal.MaterialExpressionTextureCoordinate, -1640, 760)
    stretch = scalar_param(mat, "Stretch", 0.0, -1640, 920)
    stretch_base = scalar_param(mat, "StretchBase", 0.0, -1640, 1040)
    stretch_amp = scalar_param(mat, "StretchAmp", 0.0, -1640, 1160)
    stretch_phase = scalar_param(mat, "StretchPhase", 0.0, -1640, 1280)
    stretch_freq = scalar_param(mat, "StretchFreq", 0.0, -1640, 1400)
    scale_s = scalar_param(mat, "ScaleS", 1.0, -1400, 920)
    scale_t = scalar_param(mat, "ScaleT", 1.0, -1400, 1040)
    scroll_s = scalar_param(mat, "ScrollS", 0.0, -1400, 1160)
    scroll_t = scalar_param(mat, "ScrollT", 0.0, -1400, 1280)
    moved = custom_node(
        mat,
        unreal.CustomMaterialOutputType.CMOT_FLOAT2,
        "float2 uv = UV;\n"
        "if (Stretch > 0.5) {\n"
        "    float turns = frac(StretchPhase + Time * StretchFreq);\n"
        "    float s = 0.0;\n"
        "    if (Stretch < 1.5) s = sin(turns * 6.28318530718);\n"
        "    else if (Stretch < 2.5) s = (turns < 0.5) ? 1.0 : -1.0;\n"
        "    else if (Stretch < 3.5) {\n"
        "        if (turns < 0.25) s = turns / 0.25;\n"
        "        else if (turns < 0.5) s = 1.0 - (turns - 0.25) / 0.25;\n"
        "        else if (turns < 0.75) s = -(turns - 0.5) / 0.25;\n"
        "        else s = -1.0 + (turns - 0.75) / 0.25;\n"
        "    } else if (Stretch < 4.5) s = turns;\n"
        "    else if (Stretch < 5.5) s = 1.0 - turns;\n"
        "    float w = StretchBase + s * StretchAmp;\n"
        "    if (abs(w) < 0.001) w = (w < 0.0) ? -0.001 : 0.001;\n"
        "    float p = 1.0 / w;\n"
        "    uv = (uv - 0.5) * p + 0.5;\n"
        "}\n"
        "uv *= float2(ScaleS, ScaleT);\n"
        "uv += float2(frac(ScrollS * Time), frac(ScrollT * Time));\n"
        "return uv;\n",
        ("UV", "Time", "Stretch", "StretchBase", "StretchAmp", "StretchPhase", "StretchFreq", "ScaleS", "ScaleT", "ScrollS", "ScrollT"),
        -980,
        780,
    )
    link(uv, "", moved, "UV")
    link(time, "", moved, "Time")
    link(stretch, "", moved, "Stretch")
    link(stretch_base, "", moved, "StretchBase")
    link(stretch_amp, "", moved, "StretchAmp")
    link(stretch_phase, "", moved, "StretchPhase")
    link(stretch_freq, "", moved, "StretchFreq")
    link(scale_s, "", moved, "ScaleS")
    link(scale_t, "", moved, "ScaleT")
    link(scroll_s, "", moved, "ScrollS")
    link(scroll_t, "", moved, "ScrollT")
    glow = expr(mat, unreal.MaterialExpressionTextureSampleParameter2D, -620, 700)
    glow.set_editor_property("parameter_name", "Glow")
    glow.set_editor_property("texture", white_texture())
    link(moved, "", glow, "Coordinates")
    wave = scalar_param(mat, "Wave", 0.0, -620, 980)
    wave_base = scalar_param(mat, "WaveBase", 0.0, -620, 1100)
    wave_amp = scalar_param(mat, "WaveAmp", 0.0, -620, 1220)
    wave_phase = scalar_param(mat, "WavePhase", 0.0, -620, 1340)
    wave_freq = scalar_param(mat, "WaveFreq", 0.0, -620, 1460)
    level = custom_node(
        mat,
        unreal.CustomMaterialOutputType.CMOT_FLOAT1,
        "if (Wave < 0.5) return 1.0;\n"
        "float turns = frac(WavePhase + Time * WaveFreq);\n"
        "float s = 0.0;\n"
        "if (Wave < 1.5) s = sin(turns * 6.28318530718);\n"
        "else if (Wave < 2.5) s = (turns < 0.5) ? 1.0 : -1.0;\n"
        "else if (Wave < 3.5) {\n"
        "    if (turns < 0.25) s = turns / 0.25;\n"
        "    else if (turns < 0.5) s = 1.0 - (turns - 0.25) / 0.25;\n"
        "    else if (turns < 0.75) s = -(turns - 0.5) / 0.25;\n"
        "    else s = -1.0 + (turns - 0.75) / 0.25;\n"
        "} else if (Wave < 4.5) s = turns;\n"
        "else if (Wave < 5.5) s = 1.0 - turns;\n"
        "else return 1.0;\n"
        "return saturate((WaveBase + s * WaveAmp) * 0.5);\n",
        ("Time", "Wave", "WaveBase", "WaveAmp", "WavePhase", "WaveFreq"),
        -280,
        980,
    )
    link(time, "", level, "Time")
    link(wave, "", level, "Wave")
    link(wave_base, "", level, "WaveBase")
    link(wave_amp, "", level, "WaveAmp")
    link(wave_phase, "", level, "WavePhase")
    link(wave_freq, "", level, "WaveFreq")
    glow_rgb = expr(mat, unreal.MaterialExpressionComponentMask, -280, 720)
    glow_rgb.set_editor_property("r", True)
    glow_rgb.set_editor_property("g", True)
    glow_rgb.set_editor_property("b", True)
    glow_rgb.set_editor_property("a", False)
    link(glow, "", glow_rgb, "Input")
    pulsed = expr(mat, unreal.MaterialExpressionMultiply, -40, 760)
    link(glow_rgb, "", pulsed, "A")
    link(level, "", pulsed, "B")
    amount = scalar_param(mat, "GlowAmount", 0.0, -40, 980)
    pulse = expr(mat, unreal.MaterialExpressionMultiply, 180, 760)
    link(pulsed, "", pulse, "A")
    link(amount, "", pulse, "B")
    emit = expr(mat, unreal.MaterialExpressionAdd, 400, 200)
    link(lit, "", emit, "A")
    link(pulse, "", emit, "B")
    plug(dbuffer_tint(mat, emit, 620, 200), "", unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    plug(albedo, "", unreal.MaterialProperty.MP_BASE_COLOR)
    plug(const1(mat, 1.0, 400, 400), "", unreal.MaterialProperty.MP_ROUGHNESS)
    plug(const1(mat, 0.0, 400, 480), "", unreal.MaterialProperty.MP_SPECULAR)
    plug(const1(mat, 0.0, 400, 560), "", unreal.MaterialProperty.MP_METALLIC)
    finish(mat)


def make_lit_vertex():
    mat = new_material("M_LitVertex")
    set_surface(mat, unreal.BlendMode.BLEND_OPAQUE, unreal.MaterialShadingModel.MSM_DEFAULT_LIT, False)
    vert = expr(mat, unreal.MaterialExpressionVertexColor, -400, 0)
    lit_tail(mat, vert)
    finish(mat)


def make_lit_color():
    mat = new_material("M_LitColor")
    set_surface(mat, unreal.BlendMode.BLEND_OPAQUE, unreal.MaterialShadingModel.MSM_DEFAULT_LIT, False)
    lit_tail(mat, color_param(mat, -400, 0))
    finish(mat)


def make_view_flat():
    mat = new_material("M_ViewFlat")
    set_surface(mat, unreal.BlendMode.BLEND_TRANSLUCENT, unreal.MaterialShadingModel.MSM_UNLIT, True)
    plug(color_param(mat, -400, 0), "", unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    plug(const1(mat, 1.0, -400, 180), "", unreal.MaterialProperty.MP_OPACITY)
    finish(mat)


def make_fx_vertex(name, blend):
    mat = new_material(name)
    set_surface(mat, blend, unreal.MaterialShadingModel.MSM_UNLIT, False)
    vert = expr(mat, unreal.MaterialExpressionVertexColor, -400, 0)
    plug(vert, "", unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    if blend == unreal.BlendMode.BLEND_TRANSLUCENT:
        plug(vert, "A", unreal.MaterialProperty.MP_OPACITY)
    finish(mat)


def make_skin():
    mat = new_material("M_Skin")
    set_surface(mat, unreal.BlendMode.BLEND_OPAQUE, unreal.MaterialShadingModel.MSM_DEFAULT_LIT, False)
    tex = albedo(mat, False, -600, 0)
    scale = const1(mat, 0.55, -400, 180)
    glow = expr(mat, unreal.MaterialExpressionMultiply, -200, 80)
    link(tex, "", glow, "A")
    link(scale, "", glow, "B")
    plug(tex, "", unreal.MaterialProperty.MP_BASE_COLOR)
    plug(glow, "", unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    plug(const1(mat, 1.0, -200, 260), "", unreal.MaterialProperty.MP_ROUGHNESS)
    plug(const1(mat, 0.0, -200, 380), "", unreal.MaterialProperty.MP_SPECULAR)
    finish(mat)


def make_view_skin():
    mat = new_material("M_ViewSkin")
    set_surface(mat, unreal.BlendMode.BLEND_OPAQUE, unreal.MaterialShadingModel.MSM_UNLIT, False)
    plug(albedo(mat, False, -400, 0), "", unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    finish(mat)


def make_add_linear():
    mat = new_material("M_AddLinear")
    set_surface(mat, unreal.BlendMode.BLEND_ADDITIVE, unreal.MaterialShadingModel.MSM_UNLIT, False)
    plug(albedo(mat, True, -400, 0), "", unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    finish(mat)


def make_add_flame():
    # Dim texels are a disc wider than the rocket. Keep the hot core.
    mat = new_material("M_AddFlame")
    set_surface(mat, unreal.BlendMode.BLEND_ADDITIVE, unreal.MaterialShadingModel.MSM_UNLIT, False)
    tex = albedo(mat, False, -800, 0)
    red = channel(mat, tex, "R", -560, -80)
    green = channel(mat, tex, "G", -560, 40)
    blue = channel(mat, tex, "B", -560, 160)
    hottest = maximum(mat, maximum(mat, red, green, -360, -20), blue, -180, 40)
    step = expr(mat, unreal.MaterialExpressionSmoothStep, -20, 40)
    step.set_editor_property("const_min", 0.25)
    step.set_editor_property("const_max", 0.55)
    link(hottest, "", step, "Value")
    glow = expr(mat, unreal.MaterialExpressionMultiply, 180, 0)
    link(tex, "", glow, "A")
    link(step, "", glow, "B")
    plug(glow, "", unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    finish(mat)


def vec_param(mat, name, x, y):
    node = expr(mat, unreal.MaterialExpressionVectorParameter, x, y)
    node.set_editor_property("parameter_name", name)
    node.set_editor_property("default_value", unreal.LinearColor(0.0, 0.0, 0.0, 1.0))
    return node


def step_ge(mat, threshold, value, x, y):
    # 1 when value >= threshold. Matches HLSL step(y, x).
    node = expr(mat, unreal.MaterialExpressionStep, x, y)
    link(threshold, "", node, "Y")
    link(value, "", node, "X")
    return node


def multiply(mat, a, b, x, y):
    node = expr(mat, unreal.MaterialExpressionMultiply, x, y)
    link(a, "", node, "A")
    link(b, "", node, "B")
    return node


def fog_curve(mat, gap, depth_param, x, y):
    # Quake's fog table is the square root of distance over fogparms depth.
    div = expr(mat, unreal.MaterialExpressionDivide, x, y)
    link(gap, "", div, "A")
    link(depth_param, "", div, "B")
    sat = expr(mat, unreal.MaterialExpressionSaturate, x + 180, y)
    link(div, "", sat, "Input")
    root = expr(mat, unreal.MaterialExpressionSquareRoot, x + 360, y)
    link(sat, "", root, "Input")
    return root


def make_fog_distance():
    # The full-screen pass painted every pixel of the map. It stays clear.
    mat = new_material("M_FogDistance")
    mat.set_editor_property("material_domain", unreal.MaterialDomain.MD_POST_PROCESS)
    mat.set_editor_property("blendable_location", unreal.BlendableLocation.BL_SCENE_COLOR_AFTER_TONEMAPPING)
    mat.set_editor_property("blend_mode", unreal.BlendMode.BLEND_TRANSLUCENT)
    mat.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_UNLIT)
    plug(const3(mat, 0.0, 0.0, 0.0, -200, 0), "", unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    plug(const1(mat, 0.0, -200, 180), "", unreal.MaterialProperty.MP_OPACITY)
    finish(mat)


def custom_node(mat, output, code, inputs, x, y):
    node = expr(mat, unreal.MaterialExpressionCustom, x, y)
    node.set_editor_property("output_type", output)
    node.set_editor_property("code", code)
    pins = []
    for name in inputs:
        pin = unreal.CustomInput()
        pin.set_editor_property("input_name", name)
        pins.append(pin)
    node.set_editor_property("inputs", pins)
    return node


def make_lava():
    # lavahell is opaque, nolightmap, tcMod turb 0 .2 0 .1, and a 100-unit
    # sine along the normal (base 3, amplitude 2, phase 0.1, freq 0.1).
    # Quake's sine table is one cycle, so the argument is in turns.
    mat = new_material("M_Lava")
    set_surface(mat, unreal.BlendMode.BLEND_OPAQUE, unreal.MaterialShadingModel.MSM_UNLIT, False)
    mat.set_editor_property("used_with_nanite", True)
    tex = albedo(mat, False, -200, 0)
    uv = expr(mat, unreal.MaterialExpressionTextureCoordinate, -900, -80)
    pos = expr(mat, unreal.MaterialExpressionWorldPosition, -900, 80)
    time = expr(mat, unreal.MaterialExpressionTime, -900, 240)
    normal = expr(mat, unreal.MaterialExpressionVertexNormalWS, -900, 400)
    turb = custom_node(
        mat,
        unreal.CustomMaterialOutputType.CMOT_FLOAT2,
        "float3 q = float3(WorldPos.x, -WorldPos.y, WorldPos.z) / 2.54;\n"
        "float now = Time * 0.1;\n"
        "float k = 0.125 / 128.0;\n"
        "const float turn = 6.28318530718;\n"
        "float2 st = UV;\n"
        "st.x += sin(((q.x + q.z) * k + now) * turn) * 0.2;\n"
        "st.y += sin((q.y * k + now) * turn) * 0.2;\n"
        "return st;\n",
        ("UV", "WorldPos", "Time"),
        -560,
        40,
    )
    link(uv, "", turb, "UV")
    link(pos, "", turb, "WorldPos")
    link(time, "", turb, "Time")
    link(turb, "", tex, "Coordinates")
    plug(tex, "", unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    wave = custom_node(
        mat,
        unreal.CustomMaterialOutputType.CMOT_FLOAT3,
        "float3 q = float3(WorldPos.x, -WorldPos.y, WorldPos.z) / 2.54;\n"
        "float off = (q.x + q.y + q.z) * 0.01;\n"
        "float now = 0.1 + off + Time * 0.1;\n"
        "float scale = 3.0 + sin(now * 6.28318530718) * 2.0;\n"
        "return Normal * (scale * 2.54);\n",
        ("WorldPos", "Time", "Normal"),
        -200,
        280,
    )
    link(pos, "", wave, "WorldPos")
    link(time, "", wave, "Time")
    link(normal, "", wave, "Normal")
    plug(wave, "", unreal.MaterialProperty.MP_WORLD_POSITION_OFFSET)
    finish(mat)


def dbuffer_tint(mat, lit, x, y):
    # DBufferA stores premultiplied color, and alpha is one minus coverage.
    # An empty buffer is (0, 0, 0, 1), so lit * a + rgb leaves the wall alone.
    # A bullet decal darkens the emissive the same way it darkens base color.
    buf = expr(mat, unreal.MaterialExpressionDBufferTexture, x, y)
    buf.set_editor_property("d_buffer_texture_id", unreal.DBufferTextureId.DBT_A)
    rgb = expr(mat, unreal.MaterialExpressionComponentMask, x + 220, y - 40)
    rgb.set_editor_property("r", True)
    rgb.set_editor_property("g", True)
    rgb.set_editor_property("b", True)
    rgb.set_editor_property("a", False)
    link(buf, "", rgb, "Input")
    cover = expr(mat, unreal.MaterialExpressionComponentMask, x + 220, y + 80)
    cover.set_editor_property("r", False)
    cover.set_editor_property("g", False)
    cover.set_editor_property("b", False)
    cover.set_editor_property("a", True)
    link(buf, "", cover, "Input")
    kept = expr(mat, unreal.MaterialExpressionMultiply, x + 440, y)
    link(lit, "", kept, "A")
    link(cover, "", kept, "B")
    out = expr(mat, unreal.MaterialExpressionAdd, x + 640, y)
    link(kept, "", out, "A")
    link(rgb, "", out, "B")
    return out


def scalar_param(mat, name, value, x, y):
    node = expr(mat, unreal.MaterialExpressionScalarParameter, x, y)
    node.set_editor_property("parameter_name", name)
    node.set_editor_property("default_value", value)
    return node


def import_pak_image(entry, asset_name):
    # Shared pictures the shaders sample but the mesh does not carry as its own
    # slot. Porter content stays out of git. A missing pak leaves white.
    import os
    import tempfile
    import zipfile

    dest = "/Game/Porter/Shared/" + asset_name
    if unreal.EditorAssetLibrary.does_asset_exist(dest):
        print("IMPORT texture " + asset_name)
        return unreal.EditorAssetLibrary.load_asset(dest)
    pak = os.environ.get(
        "IOQ3_PAK",
        r"D:\SteamLibrary\steamapps\common\Quake 3 Arena\baseq3\pak0.pk3",
    )
    if not os.path.isfile(pak):
        print("IMPORT " + asset_name + " pak missing")
        return None
    with zipfile.ZipFile(pak) as archive:
        raw = archive.read(entry)
    folder = os.path.join(tempfile.gettempdir(), "ioq3-spike")
    os.makedirs(folder, exist_ok=True)
    path = os.path.join(folder, asset_name + os.path.splitext(entry)[1])
    with open(path, "wb") as handle:
        handle.write(raw)
    task = unreal.AssetImportTask()
    task.filename = path
    task.destination_path = "/Game/Porter/Shared"
    task.destination_name = asset_name
    task.automated = True
    task.save = True
    task.replace_existing = True
    unreal.AssetToolsHelpers.get_asset_tools().import_asset_tasks([task])
    if not unreal.EditorAssetLibrary.does_asset_exist(dest):
        fail("could not import " + asset_name)
    print("IMPORT texture " + asset_name)
    return unreal.EditorAssetLibrary.load_asset(dest)


def import_firegorre():
    return import_pak_image("textures/sfx/firegorre.tga", "T_FireGorre")


def frame_rgb(mat, name, tex, x, y):
    sample = albedo(mat, False, x, y)
    sample.set_editor_property("parameter_name", name)
    if tex is not None:
        sample.set_editor_property("texture", tex)
    rgb = expr(mat, unreal.MaterialExpressionComponentMask, x + 280, y)
    rgb.set_editor_property("r", True)
    rgb.set_editor_property("g", True)
    rgb.set_editor_property("b", True)
    rgb.set_editor_property("a", False)
    link(sample, "", rgb, "Input")
    return rgb


def make_banner():
    # protobanner is two waves. banner_strgg is the second wave only.
    # deformVertexes wave <div> sin 0 3 0 <freq>, offset along the normal.
    mat = new_material("M_Banner")
    set_surface(mat, unreal.BlendMode.BLEND_MASKED, unreal.MaterialShadingModel.MSM_UNLIT, False)
    mat.set_editor_property("opacity_mask_clip_value", 0.5)
    tex = albedo(mat, False, -200, -80)
    dim = expr(mat, unreal.MaterialExpressionMultiply, 40, -40)
    link(tex, "", dim, "A")
    link(const1(mat, 0.45, -40, 40), "", dim, "B")
    plug(dim, "", unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    plug(tex, "A", unreal.MaterialProperty.MP_OPACITY_MASK)
    pos = expr(mat, unreal.MaterialExpressionWorldPosition, -980, 200)
    time = expr(mat, unreal.MaterialExpressionTime, -980, 360)
    normal = expr(mat, unreal.MaterialExpressionVertexNormalWS, -980, 520)
    amp1 = scalar_param(mat, "Amp1", 0.0, -980, 680)
    freq1 = scalar_param(mat, "Freq1", 0.2, -780, 680)
    spread1 = scalar_param(mat, "Spread1", 1.0 / 30.0, -580, 680)
    amp2 = scalar_param(mat, "Amp2", 3.0, -980, 840)
    freq2 = scalar_param(mat, "Freq2", 0.7, -780, 840)
    spread2 = scalar_param(mat, "Spread2", 0.01, -580, 840)
    wave = custom_node(
        mat,
        unreal.CustomMaterialOutputType.CMOT_FLOAT3,
        "float3 q = float3(WorldPos.x, -WorldPos.y, WorldPos.z) / 2.54;\n"
        "float along = q.x + q.y + q.z;\n"
        "const float turn = 6.28318530718;\n"
        "float scale = Amp1 * sin((along * Spread1 + Time * Freq1) * turn);\n"
        "scale += Amp2 * sin((along * Spread2 + Time * Freq2) * turn);\n"
        "return Normal * (scale * 2.54);\n",
        ("WorldPos", "Time", "Normal", "Amp1", "Freq1", "Spread1", "Amp2", "Freq2", "Spread2"),
        -240,
        360,
    )
    link(pos, "", wave, "WorldPos")
    link(time, "", wave, "Time")
    link(normal, "", wave, "Normal")
    link(amp1, "", wave, "Amp1")
    link(freq1, "", wave, "Freq1")
    link(spread1, "", wave, "Spread1")
    link(amp2, "", wave, "Amp2")
    link(freq2, "", wave, "Freq2")
    link(spread2, "", wave, "Spread2")
    plug(wave, "", unreal.MaterialProperty.MP_WORLD_POSITION_OFFSET)
    finish(mat)


def make_fire_sheet(fire_tex):
    # skullarch, killblock, demon block, and the floor grate: firegorre
    # scrolls at 1 cycle/s under the cutout. turb amplitude is 0.25.
    mat = new_material("M_FireSheet")
    set_surface(mat, unreal.BlendMode.BLEND_OPAQUE, unreal.MaterialShadingModel.MSM_UNLIT, False)
    stone = albedo(mat, False, -180, -120)
    fire = albedo(mat, False, -180, 80)
    fire.set_editor_property("parameter_name", "Fire")
    if fire_tex is not None:
        fire.set_editor_property("texture", fire_tex)
    uv = expr(mat, unreal.MaterialExpressionTextureCoordinate, -1100, 200)
    pos = expr(mat, unreal.MaterialExpressionWorldPosition, -1100, 360)
    time = expr(mat, unreal.MaterialExpressionTime, -1100, 520)
    scale = scalar_param(mat, "Scale", 1.5, -1100, 680)
    freq = scalar_param(mat, "TurbFreq", 1.6, -900, 680)
    turb = custom_node(
        mat,
        unreal.CustomMaterialOutputType.CMOT_FLOAT2,
        "float3 q = float3(WorldPos.x, -WorldPos.y, WorldPos.z) / 2.54;\n"
        "float now = Time * TurbFreq;\n"
        "float k = 0.125 / 128.0;\n"
        "const float turn = 6.28318530718;\n"
        "float2 st = UV * Scale;\n"
        "st.y += Time * Scale;\n"
        "st.x += sin(((q.x + q.z) * k + now) * turn) * 0.25;\n"
        "st.y += sin((q.y * k + now) * turn) * 0.25;\n"
        "return st;\n",
        ("UV", "WorldPos", "Time", "Scale", "TurbFreq"),
        -640,
        280,
    )
    link(uv, "", turb, "UV")
    link(pos, "", turb, "WorldPos")
    link(time, "", turb, "Time")
    link(scale, "", turb, "Scale")
    link(freq, "", turb, "TurbFreq")
    link(turb, "", fire, "Coordinates")
    stone_rgb = expr(mat, unreal.MaterialExpressionComponentMask, 80, -40)
    stone_rgb.set_editor_property("r", True)
    stone_rgb.set_editor_property("g", True)
    stone_rgb.set_editor_property("b", True)
    stone_rgb.set_editor_property("a", False)
    link(stone, "", stone_rgb, "Input")
    fire_rgb = expr(mat, unreal.MaterialExpressionComponentMask, 80, 160)
    fire_rgb.set_editor_property("r", True)
    fire_rgb.set_editor_property("g", True)
    fire_rgb.set_editor_property("b", True)
    fire_rgb.set_editor_property("a", False)
    link(fire, "", fire_rgb, "Input")
    mixed = expr(mat, unreal.MaterialExpressionLinearInterpolate, 320, 40)
    link(fire_rgb, "", mixed, "A")
    link(stone_rgb, "", mixed, "B")
    link(stone, "A", mixed, "Alpha")
    # The composite is the Quake stages before the lightmap. Default white
    # and scale 1 leave a sheet with no atlas unchanged.
    light = expr(mat, unreal.MaterialExpressionTextureSampleParameter2D, 320, 260)
    light.set_editor_property("parameter_name", "Lightmap")
    light.set_editor_property("texture", linear_white())
    light.set_editor_property("sampler_type", unreal.MaterialSamplerType.SAMPLERTYPE_LINEAR_COLOR)
    light_uv = expr(mat, unreal.MaterialExpressionTextureCoordinate, 80, 400)
    light_uv.set_editor_property("coordinate_index", 1)
    link(light_uv, "", light, "Coordinates")
    light_scale = scalar_param(mat, "LightScale", 1.0, 320, 500)
    tinted = expr(mat, unreal.MaterialExpressionMultiply, 560, 80)
    link(mixed, "", tinted, "A")
    link(light, "", tinted, "B")
    emit = expr(mat, unreal.MaterialExpressionMultiply, 780, 80)
    link(tinted, "", emit, "A")
    link(light_scale, "", emit, "B")
    plug(dbuffer_tint(mat, emit, 980, 80), "", unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    finish(mat)


def make_flame(frames):
    # animMap 10 of flame1 through flame8. Each frame lasts 1/10 s.
    # frac(Time * speed) * count would play all eight frames in one frame.
    mat = new_material("M_FlameAnim")
    set_surface(mat, unreal.BlendMode.BLEND_ADDITIVE, unreal.MaterialShadingModel.MSM_UNLIT, False)
    time = expr(mat, unreal.MaterialExpressionTime, -400, 0)
    names = []
    rgbs = []
    for i in range(8):
        name = "F{0}".format(i)
        names.append(name)
        tex = frames[i] if frames and i < len(frames) else None
        rgbs.append(frame_rgb(mat, name, tex, -1100, -80 + i * 140))
    pick = custom_node(
        mat,
        unreal.CustomMaterialOutputType.CMOT_FLOAT3,
        "float t = frac(Time * 10.0 / 8.0) * 8.0;\n"
        "int i = clamp((int)t, 0, 7);\n"
        "float w = frac(t);\n"
        "float3 a = F0;\n"
        "float3 b = F1;\n"
        "if (i == 1) { a = F1; b = F2; }\n"
        "else if (i == 2) { a = F2; b = F3; }\n"
        "else if (i == 3) { a = F3; b = F4; }\n"
        "else if (i == 4) { a = F4; b = F5; }\n"
        "else if (i == 5) { a = F5; b = F6; }\n"
        "else if (i == 6) { a = F6; b = F7; }\n"
        "else if (i == 7) { a = F7; b = F0; }\n"
        "return lerp(a, b, w);\n",
        tuple(["Time"] + names),
        -200,
        200,
    )
    link(time, "", pick, "Time")
    for name, rgb in zip(names, rgbs):
        link(rgb, "", pick, name)
    plug(pick, "", unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    finish(mat)


def make_screen(letters):
    # computer_blocks17 keeps its bezel and adds the letters animMap at 2 fps.
    # Eight steps, so the list lasts 4 seconds. The list is letters1,2,3,5,4,5,5,5.
    mat = new_material("M_ScreenAnim")
    set_surface(mat, unreal.BlendMode.BLEND_OPAQUE, unreal.MaterialShadingModel.MSM_UNLIT, False)
    bezel = albedo(mat, False, -200, -200)
    bezel_rgb = expr(mat, unreal.MaterialExpressionComponentMask, 40, -160)
    bezel_rgb.set_editor_property("r", True)
    bezel_rgb.set_editor_property("g", True)
    bezel_rgb.set_editor_property("b", True)
    bezel_rgb.set_editor_property("a", False)
    link(bezel, "", bezel_rgb, "Input")
    dim = expr(mat, unreal.MaterialExpressionMultiply, 220, -160)
    link(bezel_rgb, "", dim, "A")
    link(const1(mat, 0.45, 40, -80), "", dim, "B")
    time = expr(mat, unreal.MaterialExpressionTime, -400, 80)
    names = []
    rgbs = []
    for i in range(5):
        name = "L{0}".format(i)
        names.append(name)
        tex = letters[i] if letters and i < len(letters) else None
        rgbs.append(frame_rgb(mat, name, tex, -1100, i * 140))
    pick = custom_node(
        mat,
        unreal.CustomMaterialOutputType.CMOT_FLOAT3,
        "float t = frac(Time * 2.0 / 8.0) * 8.0;\n"
        "int i = clamp((int)t, 0, 7);\n"
        "int seq[8] = {0, 1, 2, 4, 3, 4, 4, 4};\n"
        "int n = seq[i];\n"
        "if (n == 1) return L1;\n"
        "if (n == 2) return L2;\n"
        "if (n == 3) return L3;\n"
        "if (n == 4) return L4;\n"
        "return L0;\n",
        tuple(["Time"] + names),
        -200,
        200,
    )
    link(time, "", pick, "Time")
    for name, rgb in zip(names, rgbs):
        link(rgb, "", pick, name)
    glow = expr(mat, unreal.MaterialExpressionAdd, 200, 40)
    link(dim, "", glow, "A")
    link(pick, "", glow, "B")
    plug(glow, "", unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    finish(mat)


def sample_at(mat, name, tex, coords, x, y):
    sample = albedo(mat, False, x, y)
    sample.set_editor_property("parameter_name", name)
    if tex is not None:
        sample.set_editor_property("texture", tex)
    link(coords, "", sample, "Coordinates")
    rgb = expr(mat, unreal.MaterialExpressionComponentMask, x + 280, y)
    rgb.set_editor_property("r", True)
    rgb.set_editor_property("g", True)
    rgb.set_editor_property("b", True)
    rgb.set_editor_property("a", False)
    link(sample, "", rgb, "Input")
    return rgb


def make_conduit(tex2, tex3):
    # Base panel stays. animMap 10 of conduit2 then conduit3 fades with an
    # inverse saw at the same 10 Hz. Two more stages mirror U and pulse:
    # sine .5 .5 0 7, and triangle .2 1 0 9. Commented stages stay out.
    mat = new_material("M_Conduit")
    set_surface(mat, unreal.BlendMode.BLEND_ADDITIVE, unreal.MaterialShadingModel.MSM_UNLIT, False)
    uv = expr(mat, unreal.MaterialExpressionTextureCoordinate, -1400, 0)
    mirror = custom_node(
        mat,
        unreal.CustomMaterialOutputType.CMOT_FLOAT2,
        "return float2(-UV.x, UV.y);\n",
        ("UV",),
        -1100,
        160,
    )
    link(uv, "", mirror, "UV")
    base = sample_at(mat, "Albedo", None, uv, -800, -200)
    c2 = sample_at(mat, "C2", tex2, uv, -800, 40)
    c3 = sample_at(mat, "C3", tex3, uv, -800, 280)
    c2m = sample_at(mat, "C2", tex2, mirror, -800, 520)
    c3m = sample_at(mat, "C3", tex3, mirror, -800, 760)
    time = expr(mat, unreal.MaterialExpressionTime, -1400, 400)
    glow = custom_node(
        mat,
        unreal.CustomMaterialOutputType.CMOT_FLOAT3,
        "float t = Time * 10.0;\n"
        "float fade = 1.0 - frac(t);\n"
        "float3 anim = (frac(floor(t) * 0.5) < 0.25) ? C2 : C3;\n"
        "float s = saturate(0.5 + 0.5 * sin(Time * 7.0 * 6.28318530718));\n"
        "float p = frac(Time * 9.0);\n"
        "float tri = (p < 0.25) ? (p * 4.0) : ((p < 0.5) ? (2.0 - p * 4.0) : ((p < 0.75) ? (-(p - 0.5) * 4.0) : (-1.0 + (p - 0.75) * 4.0)));\n"
        "float tg = saturate(0.2 + tri);\n"
        "return Base * 0.45 + anim * fade + C2m * s + C3m * tg;\n",
        ("Time", "Base", "C2", "C3", "C2m", "C3m"),
        -200,
        280,
    )
    link(time, "", glow, "Time")
    link(base, "", glow, "Base")
    link(c2, "", glow, "C2")
    link(c3, "", glow, "C3")
    link(c2m, "", glow, "C2m")
    link(c3m, "", glow, "C3m")
    plug(glow, "", unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    finish(mat)


def const3(mat, r, g, b, x, y):
    node = expr(mat, unreal.MaterialExpressionConstant3Vector, x, y)
    node.set_editor_property("constant", unreal.LinearColor(r, g, b, 1.0))
    return node


def append3(mat, xnode, ynode, znode, x, y):
    xy = expr(mat, unreal.MaterialExpressionAppendVector, x, y)
    link(xnode, "", xy, "A")
    link(ynode, "", xy, "B")
    xyz = expr(mat, unreal.MaterialExpressionAppendVector, x + 180, y)
    link(xy, "", xyz, "A")
    link(znode, "", xyz, "B")
    return xyz


def transform_vector(mat, src, source, dest, x, y):
    node = expr(mat, unreal.MaterialExpressionTransform, x, y)
    node.set_editor_property("transform_source_type", source)
    node.set_editor_property("transform_type", dest)
    link(src, "", node, "Input")
    return node


def make_q3_sprite():
    # autoSprite faces the camera around the quad center stored in UV2/UV3.
    # autoSprite2 pivots on the long axis in UV4/UV5. Radius 0 leaves the
    # baked corner. SpriteMode 1 is the camera quad, 2 is the axis pivot.
    mat = new_material("M_Q3Sprite")
    set_surface(mat, unreal.BlendMode.BLEND_ADDITIVE, unreal.MaterialShadingModel.MSM_UNLIT, False)
    # The blend mesh is static. UE skips its world-position offset unless the
    # material demands it, and a skipped offset leaves the baked quad edge-on.
    mat.set_editor_property("always_evaluate_world_position_offset", True)
    albedo = expr(mat, unreal.MaterialExpressionTextureSampleParameter2D, -400, -200)
    albedo.set_editor_property("parameter_name", "Albedo")
    albedo.set_editor_property("texture", white_texture())
    plug(albedo, "", unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    uv0 = expr(mat, unreal.MaterialExpressionTextureCoordinate, -1600, 200)
    uv2 = expr(mat, unreal.MaterialExpressionTextureCoordinate, -1600, 360)
    uv2.set_editor_property("coordinate_index", 2)
    uv3 = expr(mat, unreal.MaterialExpressionTextureCoordinate, -1600, 520)
    uv3.set_editor_property("coordinate_index", 3)
    uv4 = expr(mat, unreal.MaterialExpressionTextureCoordinate, -1600, 680)
    uv4.set_editor_property("coordinate_index", 4)
    uv5 = expr(mat, unreal.MaterialExpressionTextureCoordinate, -1600, 840)
    uv5.set_editor_property("coordinate_index", 5)
    cx = channel(mat, uv2, "R", -1360, 280)
    cy = channel(mat, uv2, "G", -1360, 400)
    cz = channel(mat, uv3, "R", -1360, 520)
    radius = channel(mat, uv3, "G", -1360, 640)
    mx = channel(mat, uv4, "R", -1360, 760)
    my = channel(mat, uv4, "G", -1360, 880)
    mz = channel(mat, uv5, "R", -1360, 1000)
    hundred = const1(mat, 100.0, -1360, 1120)
    center_m = append3(mat, cx, cz, cy, -1100, 360)
    major_m = append3(mat, mx, mz, my, -1100, 760)
    center_local = expr(mat, unreal.MaterialExpressionMultiply, -820, 360)
    link(center_m, "", center_local, "A")
    link(hundred, "", center_local, "B")
    major_local = expr(mat, unreal.MaterialExpressionMultiply, -820, 760)
    link(major_m, "", major_local, "A")
    link(hundred, "", major_local, "B")
    center_world = expr(mat, unreal.MaterialExpressionTransformPosition, -560, 280)
    center_world.set_editor_property("transform_source_type", unreal.MaterialPositionTransformSource.TRANSFORMPOSSOURCE_LOCAL)
    center_world.set_editor_property("transform_type", unreal.MaterialPositionTransformSource.TRANSFORMPOSSOURCE_WORLD)
    link(center_local, "", center_world, "Input")
    major_world = transform_vector(
        mat,
        major_local,
        unreal.MaterialVectorCoordTransformSource.TRANSFORMSOURCE_LOCAL,
        unreal.MaterialVectorCoordTransform.TRANSFORM_WORLD,
        -560,
        680,
    )
    absolute = expr(mat, unreal.MaterialExpressionWorldPosition, -560, 80)
    absolute.set_editor_property("world_position_shader_offset", unreal.WorldPositionIncludedOffsets.WPT_EXCLUDE_ALL_SHADER_OFFSETS)
    delta = expr(mat, unreal.MaterialExpressionSubtract, -280, 200)
    link(center_world, "", delta, "A")
    link(absolute, "", delta, "B")
    # Camera space here is the view matrix after UE's axis swap: X right,
    # Y up, Z forward. (1, 0, 0) is view-right, so using it as forward
    # slides the quad along the wall and leaves it edge-on.
    view_forward = transform_vector(
        mat,
        const3(mat, 0.0, 0.0, 1.0, -820, 1100),
        unreal.MaterialVectorCoordTransformSource.TRANSFORMSOURCE_CAMERA,
        unreal.MaterialVectorCoordTransform.TRANSFORM_WORLD,
        -560,
        1040,
    )
    view_right = transform_vector(
        mat,
        const3(mat, 1.0, 0.0, 0.0, -820, 1240),
        unreal.MaterialVectorCoordTransformSource.TRANSFORMSOURCE_CAMERA,
        unreal.MaterialVectorCoordTransform.TRANSFORM_WORLD,
        -560,
        1200,
    )
    view_up = transform_vector(
        mat,
        const3(mat, 0.0, 1.0, 0.0, -820, 1380),
        unreal.MaterialVectorCoordTransformSource.TRANSFORMSOURCE_CAMERA,
        unreal.MaterialVectorCoordTransform.TRANSFORM_WORLD,
        -560,
        1360,
    )
    mode = scalar_param(mat, "SpriteMode", 1.0, -280, 400)
    offset = custom_node(
        mat,
        unreal.CustomMaterialOutputType.CMOT_FLOAT3,
        "float3 offset = float3(0.0, 0.0, 0.0);\n"
        "if (abs(Radius) > 1e-6) {\n"
        "    float cm = abs(Radius) * 100.0;\n"
        "    float signRight = UV.x < 0.5 ? -1.0 : 1.0;\n"
        "    float signUp = UV.y < 0.5 ? 1.0 : -1.0;\n"
        "    if (SpriteMode < 1.5) {\n"
        "        offset = ViewRight * (signRight * cm) + ViewUp * (signUp * cm);\n"
        "    } else {\n"
        "        float3 minor = cross(MajorWorld, ViewForward);\n"
        "        float len = length(minor);\n"
        "        if (len > 1e-6) offset = (minor / len) * (Radius * 100.0);\n"
        "        else offset = ViewRight * (signRight * cm) + ViewUp * (signUp * cm);\n"
        "    }\n"
        "}\n"
        "return offset;\n",
        ("SpriteMode", "Radius", "UV", "ViewRight", "ViewUp", "ViewForward", "MajorWorld"),
        -40,
        520,
    )
    link(mode, "", offset, "SpriteMode")
    link(radius, "", offset, "Radius")
    link(uv0, "", offset, "UV")
    link(view_right, "", offset, "ViewRight")
    link(view_up, "", offset, "ViewUp")
    link(view_forward, "", offset, "ViewForward")
    link(major_world, "", offset, "MajorWorld")
    wpo = expr(mat, unreal.MaterialExpressionAdd, 220, 360)
    link(delta, "", wpo, "A")
    link(offset, "", wpo, "B")
    plug(wpo, "", unreal.MaterialProperty.MP_WORLD_POSITION_OFFSET)
    finish(mat)


def make_q3_blend_lit():
    # A see-through surface that still had a lightmap stage. Opacity is the
    # albedo alpha. The importer overrides the blend mode to the family.
    mat = new_material("M_Q3BlendLit")
    set_surface(mat, unreal.BlendMode.BLEND_TRANSLUCENT, unreal.MaterialShadingModel.MSM_UNLIT, False)
    albedo_tex = expr(mat, unreal.MaterialExpressionTextureSampleParameter2D, -900, -80)
    albedo_tex.set_editor_property("parameter_name", "Albedo")
    albedo_tex.set_editor_property("texture", white_texture())
    light = expr(mat, unreal.MaterialExpressionTextureSampleParameter2D, -900, 200)
    light.set_editor_property("parameter_name", "Lightmap")
    light.set_editor_property("texture", linear_white())
    light.set_editor_property("sampler_type", unreal.MaterialSamplerType.SAMPLERTYPE_LINEAR_COLOR)
    light_uv = expr(mat, unreal.MaterialExpressionTextureCoordinate, -1120, 400)
    light_uv.set_editor_property("coordinate_index", 1)
    link(light_uv, "", light, "Coordinates")
    scale = scalar_param(mat, "LightScale", 4.0, -900, 520)
    tint = expr(mat, unreal.MaterialExpressionMultiply, -520, 40)
    link(albedo_tex, "", tint, "A")
    link(light, "", tint, "B")
    emit = expr(mat, unreal.MaterialExpressionMultiply, -280, 40)
    link(tint, "", emit, "A")
    link(scale, "", emit, "B")
    # DBuffer is limited to opaque and masked materials. A grate stays
    # translucent, so a wall mark does not tint it.
    plug(emit, "", unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    plug(albedo_tex, "A", unreal.MaterialProperty.MP_OPACITY)
    finish(mat)


def make_mark():
    # bullet_mrk.jpg is white on black and blends GL_ZERO, GL_ONE_MINUS_SRC_COLOR.
    # White must darken the wall. Black must leave it. The jpeg has no alpha,
    # so coverage is the texture color and the decal base color stays black.
    # UE 5.9 dropped DecalBlendMode. Base color plus opacity still lands in the DBuffer.
    mat = new_material("M_MarkDecal")
    mat.set_editor_property("material_domain", unreal.MaterialDomain.MD_DEFERRED_DECAL)
    mat.set_editor_property("blend_mode", unreal.BlendMode.BLEND_TRANSLUCENT)
    tex = albedo(mat, False, -700, 0)
    tint = expr(mat, unreal.MaterialExpressionDecalColor, -700, 220)
    tex_r = channel(mat, tex, "R", -460, 0)
    tint_r = channel(mat, tint, "R", -460, 180)
    cover = expr(mat, unreal.MaterialExpressionMultiply, -220, 80)
    link(tex_r, "", cover, "A")
    link(tint_r, "", cover, "B")
    black = const3(mat, 0.0, 0.0, 0.0, -220, 260)
    plug(black, "", unreal.MaterialProperty.MP_BASE_COLOR)
    plug(cover, "", unreal.MaterialProperty.MP_OPACITY)
    finish(mat)


def make_mark_energy():
    # plasma_mrk is GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA with vertex color.
    # The railgun multiplies by the player color. A darken decal turns that
    # into a black hole, and a blue color has no red so the hole vanishes.
    mat = new_material("M_MarkEnergy")
    mat.set_editor_property("material_domain", unreal.MaterialDomain.MD_DEFERRED_DECAL)
    mat.set_editor_property("blend_mode", unreal.BlendMode.BLEND_TRANSLUCENT)
    tex = albedo(mat, False, -700, 0)
    tint = expr(mat, unreal.MaterialExpressionDecalColor, -700, 240)
    rgb = expr(mat, unreal.MaterialExpressionMultiply, -360, 20)
    link(tex, "", rgb, "A")
    link(tint, "", rgb, "B")
    cover = expr(mat, unreal.MaterialExpressionMultiply, -360, 220)
    link(tex, "A", cover, "A")
    link(tint, "A", cover, "B")
    base = expr(mat, unreal.MaterialExpressionComponentMask, -140, 20)
    base.set_editor_property("r", True)
    base.set_editor_property("g", True)
    base.set_editor_property("b", True)
    base.set_editor_property("a", False)
    link(rgb, "", base, "Input")
    plug(base, "", unreal.MaterialProperty.MP_BASE_COLOR)
    plug(cover, "", unreal.MaterialProperty.MP_OPACITY)
    finish(mat)


def make_kill_door(ring_tex):
    # killblockgeomtrn is the q3dm1 gate. Fire fills the surface, two copies of
    # blocks18cgeomtrn2 spin and stretch over it, then the stone frame blends
    # on top. The lightmap uses dest alpha so a hole stays brighter than the stone.
    mat = new_material("M_KillDoor")
    set_surface(mat, unreal.BlendMode.BLEND_OPAQUE, unreal.MaterialShadingModel.MSM_UNLIT, False)
    stone = albedo(mat, False, -200, -200)
    fire = albedo(mat, False, -200, 40)
    fire.set_editor_property("parameter_name", "Fire")
    fire_tex = import_firegorre()
    if fire_tex is not None:
        fire.set_editor_property("texture", fire_tex)
    uv = expr(mat, unreal.MaterialExpressionTextureCoordinate, -1400, 0)
    pos = expr(mat, unreal.MaterialExpressionWorldPosition, -1400, 160)
    time = expr(mat, unreal.MaterialExpressionTime, -1400, 320)
    fire_uv = custom_node(
        mat,
        unreal.CustomMaterialOutputType.CMOT_FLOAT2,
        "float3 q = float3(WorldPos.x, -WorldPos.y, WorldPos.z) / 2.54;\n"
        "float2 st = UV;\n"
        "st.y += Time;\n"
        "float now = Time * 1.6;\n"
        "float2 off = float2(q.x + q.z, q.y);\n"
        "const float turn = 6.28318530718;\n"
        "st += 0.25 * sin(off * (turn / 1024.0) + now * turn);\n"
        "st *= 2.0;\n"
        "return st;\n",
        ("UV", "WorldPos", "Time"),
        -980,
        -40,
    )
    link(uv, "", fire_uv, "UV")
    link(pos, "", fire_uv, "WorldPos")
    link(time, "", fire_uv, "Time")
    link(fire_uv, "", fire, "Coordinates")
    ring_code = (
        "float degs = -{0} * Time;\n"
        "float rad = degs * 0.01745329252;\n"
        "float c = cos(rad);\n"
        "float s = sin(rad);\n"
        "float2 r;\n"
        "r.x = c * UV.x - s * UV.y + (0.5 - 0.5 * c + 0.5 * s);\n"
        "r.y = s * UV.x + c * UV.y + (0.5 - 0.5 * s - 0.5 * c);\n"
        "float wave = 0.8 + 0.2 * sin(6.28318530718 * Time * {1});\n"
        "float p = 1.0 / max(wave, 0.05);\n"
        "float2 st;\n"
        "st.x = p * r.x + (0.5 - 0.5 * p);\n"
        "st.y = p * r.y + (0.5 - 0.5 * p);\n"
        "return st;\n"
    )
    ring1_uv = custom_node(
        mat,
        unreal.CustomMaterialOutputType.CMOT_FLOAT2,
        ring_code.format("30.0", "0.2"),
        ("UV", "Time"),
        -980,
        200,
    )
    link(uv, "", ring1_uv, "UV")
    link(time, "", ring1_uv, "Time")
    ring2_uv = custom_node(
        mat,
        unreal.CustomMaterialOutputType.CMOT_FLOAT2,
        ring_code.format("20.0", "0.1"),
        ("UV", "Time"),
        -980,
        420,
    )
    link(uv, "", ring2_uv, "UV")
    link(time, "", ring2_uv, "Time")
    ring1 = albedo(mat, False, -520, 200)
    ring1.set_editor_property("parameter_name", "Ring")
    if ring_tex is not None:
        ring1.set_editor_property("texture", ring_tex)
    link(ring1_uv, "", ring1, "Coordinates")
    ring2 = albedo(mat, False, -520, 420)
    ring2.set_editor_property("parameter_name", "RingB")
    if ring_tex is not None:
        ring2.set_editor_property("texture", ring_tex)
    link(ring2_uv, "", ring2, "Coordinates")
    light = expr(mat, unreal.MaterialExpressionTextureSampleParameter2D, -520, 640)
    light.set_editor_property("parameter_name", "Lightmap")
    light.set_editor_property("texture", linear_white())
    light.set_editor_property("sampler_type", unreal.MaterialSamplerType.SAMPLERTYPE_LINEAR_COLOR)
    light_uv = expr(mat, unreal.MaterialExpressionTextureCoordinate, -760, 800)
    light_uv.set_editor_property("coordinate_index", 1)
    link(light_uv, "", light, "Coordinates")
    scale = scalar_param(mat, "LightScale", 4.0, -520, 860)
    mixed = custom_node(
        mat,
        unreal.CustomMaterialOutputType.CMOT_FLOAT3,
        "float3 color = Fire;\n"
        "float a = FireA;\n"
        "color = Ring1 * Ring1A + color * (1.0 - Ring1A);\n"
        "a = Ring1A * Ring1A + a * (1.0 - Ring1A);\n"
        "color = Ring2 * Ring2A + color * (1.0 - Ring2A);\n"
        "a = Ring2A * Ring2A + a * (1.0 - Ring2A);\n"
        "color = Stone * StoneA + color * (1.0 - StoneA);\n"
        "a = StoneA * StoneA + a * (1.0 - StoneA);\n"
        "float3 lit = Light * LightScale + (1.0 - a);\n"
        "return color * lit;\n",
        ("Fire", "FireA", "Ring1", "Ring1A", "Ring2", "Ring2A", "Stone", "StoneA", "Light", "LightScale"),
        -80,
        200,
    )
    link(fire, "", mixed, "Fire")
    link(fire, "A", mixed, "FireA")
    link(ring1, "", mixed, "Ring1")
    link(ring1, "A", mixed, "Ring1A")
    link(ring2, "", mixed, "Ring2")
    link(ring2, "A", mixed, "Ring2A")
    link(stone, "", mixed, "Stone")
    link(stone, "A", mixed, "StoneA")
    link(light, "", mixed, "Light")
    link(scale, "", mixed, "LightScale")
    plug(dbuffer_tint(mat, mixed, 280, 200), "", unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    finish(mat)


def linear_wrap(entry, asset_name):
    # Byte value is the multiply factor. An sRGB decode would turn the
    # three light masks into a near-black product.
    tex = import_pak_image(entry, asset_name)
    if tex is None:
        fail(asset_name + " missing")
    tex.set_editor_property("srgb", False)
    tex.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_VECTOR_DISPLACEMENTMAP)
    tex.set_editor_property("address_x", unreal.TextureAddress.TA_WRAP)
    tex.set_editor_property("address_y", unreal.TextureAddress.TA_WRAP)
    if not unreal.EditorAssetLibrary.save_loaded_asset(tex):
        fail("could not save " + asset_name)
    return tex


def pool_uv(mat, code, uv, time, x, y):
    node = custom_node(mat, unreal.CustomMaterialOutputType.CMOT_FLOAT2, code, ("UV", "Time"), x, y)
    link(uv, "", node, "UV")
    link(time, "", node, "Time")
    return node


def pool_sample(mat, name, tex, coords, x, y):
    sample = expr(mat, unreal.MaterialExpressionTextureSampleParameter2D, x, y)
    sample.set_editor_property("parameter_name", name)
    sample.set_editor_property("sampler_type", unreal.MaterialSamplerType.SAMPLERTYPE_LINEAR_COLOR)
    sample.set_editor_property("texture", tex)
    link(coords, "", sample, "Coordinates")
    return sample


def make_pool():
    # calm_poollight multiplies the framebuffer by three scrolling masks.
    # The last stage is a near-black add, which made the whole slot additive
    # and the picture drew one bright sheet. Modulate is dest * source.
    mat = new_material("M_PoolWater")
    set_surface(mat, unreal.BlendMode.BLEND_MODULATE, unreal.MaterialShadingModel.MSM_UNLIT, False)
    uv = expr(mat, unreal.MaterialExpressionTextureCoordinate, -1400, 0)
    time = expr(mat, unreal.MaterialExpressionTime, -1400, 160)
    st1 = pool_uv(
        mat,
        "float2 st = UV * float2(0.5, 0.5);\n"
        "float s = st.x;\n"
        "float t = st.y;\n"
        "st.x = s * 1.5 + t * 1.5 + 1.0;\n"
        "st.y = t + 2.0;\n"
        "st += frac(float2(-0.05, 0.001) * Time);\n"
        "return st;\n",
        uv, time, -1100, -40,
    )
    st2 = pool_uv(
        mat,
        "float2 st = UV * float2(0.5, 0.5);\n"
        "float s = st.x;\n"
        "float t = st.y;\n"
        "st.x = t + 2.0;\n"
        "st.y = s * 1.5 + t * 1.5 + 1.0;\n"
        "st += frac(float2(0.025, -0.001) * Time);\n"
        "return st;\n",
        uv, time, -1100, 200,
    )
    st3 = pool_uv(
        mat,
        "float2 st = UV * float2(0.25, 0.5);\n"
        "st += frac(float2(0.001, 0.025) * Time);\n"
        "return st;\n",
        uv, time, -1100, 440,
    )
    st4 = pool_uv(
        mat,
        "return UV * float2(0.125, 0.125);\n",
        uv, time, -1100, 640,
    )
    a = pool_sample(mat, "Pool5", linear_wrap("textures/liquids/pool3d_5c2.jpg", "T_Pool5"), st1, -700, -40)
    b = pool_sample(mat, "Pool6", linear_wrap("textures/liquids/pool3d_6c2.jpg", "T_Pool6"), st2, -700, 200)
    c = pool_sample(mat, "Pool3", linear_wrap("textures/liquids/pool3d_3c2.jpg", "T_Pool3"), st3, -700, 440)
    d = pool_sample(mat, "Caustic", linear_wrap("textures/liquids/pool3d_4b2.jpg", "T_Pool4"), st4, -700, 640)
    prod = expr(mat, unreal.MaterialExpressionMultiply, -280, 80)
    link(a, "", prod, "A")
    link(b, "", prod, "B")
    prod2 = expr(mat, unreal.MaterialExpressionMultiply, -80, 80)
    link(prod, "", prod2, "A")
    link(c, "", prod2, "B")
    tint = expr(mat, unreal.MaterialExpressionAdd, 120, 80)
    link(prod2, "", tint, "A")
    link(d, "", tint, "B")
    plug(tint, "", unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    pos = expr(mat, unreal.MaterialExpressionWorldPosition, -700, 900)
    normal = expr(mat, unreal.MaterialExpressionVertexNormalWS, -700, 1060)
    wave = custom_node(
        mat,
        unreal.CustomMaterialOutputType.CMOT_FLOAT3,
        "float3 q = float3(WorldPos.x, -WorldPos.y, WorldPos.z) / 2.54;\n"
        "float off = (q.x + q.y + q.z) / 100.0;\n"
        "float turns = 1.0 + off + Time * 0.1;\n"
        "float scale = 1.0 + sin(turns * 6.28318530718);\n"
        "return Normal * (scale * 2.54);\n",
        ("WorldPos", "Time", "Normal"),
        -280,
        980,
    )
    link(pos, "", wave, "WorldPos")
    link(time, "", wave, "Time")
    link(normal, "", wave, "Normal")
    plug(wave, "", unreal.MaterialProperty.MP_WORLD_POSITION_OFFSET)
    finish(mat)


def make_scroll(name, blend, speed_x, speed_y, disable_depth):
    mat = new_material(name)
    set_surface(mat, blend, unreal.MaterialShadingModel.MSM_UNLIT, disable_depth)
    tex = albedo(mat, False, -700, 0)
    pan = expr(mat, unreal.MaterialExpressionPanner, -980, 160)
    pan.set_editor_property("speed_x", speed_x)
    pan.set_editor_property("speed_y", speed_y)
    link(pan, "", tex, "Coordinates")
    light = expr(mat, unreal.MaterialExpressionTextureSampleParameter2D, -700, 280)
    light.set_editor_property("parameter_name", "Lightmap")
    light.set_editor_property("texture", linear_white())
    light.set_editor_property("sampler_type", unreal.MaterialSamplerType.SAMPLERTYPE_LINEAR_COLOR)
    light_uv = expr(mat, unreal.MaterialExpressionTextureCoordinate, -980, 420)
    light_uv.set_editor_property("coordinate_index", 1)
    link(light_uv, "", light, "Coordinates")
    # Scale 1 and a white atlas keep a liquid that was not copied unchanged.
    scale = scalar_param(mat, "LightScale", 1.0, -700, 560)
    tint = expr(mat, unreal.MaterialExpressionMultiply, -360, 40)
    link(tex, "", tint, "A")
    link(light, "", tint, "B")
    emit = expr(mat, unreal.MaterialExpressionMultiply, -140, 40)
    link(tint, "", emit, "A")
    link(scale, "", emit, "B")
    # DBuffer is limited to opaque and masked materials.
    visible = dbuffer_tint(mat, emit, 120, 40) if blend == unreal.BlendMode.BLEND_OPAQUE else emit
    plug(visible, "", unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    if blend == unreal.BlendMode.BLEND_TRANSLUCENT:
        plug(tex, "A", unreal.MaterialProperty.MP_OPACITY)
    finish(mat)


def make_smoke_puff():
    # smokepuff3's color is a grainy photo. In HDR that grain crawls like
    # static, and a stack of puffs becomes a noisy bank. The soft shape is
    # the alpha. The puff is a warm gray times the vertex color, decoded so
    # it does not blow out to white. Opacity stays texture alpha times vertex
    # alpha. Raising that coverage again made the trail disappear.
    mat = new_material("M_SmokePuff")
    set_surface(mat, unreal.BlendMode.BLEND_TRANSLUCENT, unreal.MaterialShadingModel.MSM_UNLIT, False)
    tex = albedo(mat, True, -700, 0)
    vert = expr(mat, unreal.MaterialExpressionVertexColor, -700, 220)
    rgb = expr(mat, unreal.MaterialExpressionComponentMask, -460, 200)
    rgb.set_editor_property("r", True)
    rgb.set_editor_property("g", True)
    rgb.set_editor_property("b", True)
    rgb.set_editor_property("a", False)
    link(vert, "", rgb, "Input")
    gray = const3(mat, 0.78, 0.76, 0.73, -460, 0)
    tint = expr(mat, unreal.MaterialExpressionMultiply, -240, 40)
    link(gray, "", tint, "A")
    link(rgb, "", tint, "B")
    decoded = expr(mat, unreal.MaterialExpressionPower, -40, 0)
    decoded.set_editor_property("const_exponent", 2.2)
    link(tint, "", decoded, "Base")
    plug(decoded, "", unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    opacity = expr(mat, unreal.MaterialExpressionMultiply, -40, 240)
    link(tex, "A", opacity, "A")
    link(vert, "A", opacity, "B")
    plug(opacity, "", unreal.MaterialProperty.MP_OPACITY)
    finish(mat)


def smoke_only():
    make_smoke_puff()
    print("IMPORT smoke puff")


def make_fx_texture(name, blend):
    mat = new_material(name)
    set_surface(mat, blend, unreal.MaterialShadingModel.MSM_UNLIT, False)
    tex = albedo(mat, True, -700, 0)
    vert = expr(mat, unreal.MaterialExpressionVertexColor, -700, 200)
    tint = expr(mat, unreal.MaterialExpressionMultiply, -460, 40)
    link(tex, "", tint, "A")
    link(vert, "", tint, "B")
    rgb = expr(mat, unreal.MaterialExpressionComponentMask, -260, 0)
    rgb.set_editor_property("r", True)
    rgb.set_editor_property("g", True)
    rgb.set_editor_property("b", True)
    rgb.set_editor_property("a", False)
    link(tint, "", rgb, "Input")
    glow = expr(mat, unreal.MaterialExpressionMultiply, -40, 40)
    link(rgb, "", glow, "A")
    link(vert, "A", glow, "B")
    plug(glow, "", unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    if blend == unreal.BlendMode.BLEND_TRANSLUCENT:
        opacity = expr(mat, unreal.MaterialExpressionMultiply, -40, 220)
        link(tex, "A", opacity, "A")
        link(vert, "A", opacity, "B")
        plug(opacity, "", unreal.MaterialProperty.MP_OPACITY)
    finish(mat)


def wrap_texture(tex):
    tex.set_editor_property("address_x", unreal.TextureAddress.TA_WRAP)
    tex.set_editor_property("address_y", unreal.TextureAddress.TA_WRAP)
    if not unreal.EditorAssetLibrary.save_loaded_asset(tex):
        fail("could not save " + tex.get_name())
    return tex


def make_q3_tesla():
    # teslacoil is the electric tendril. The lightmap stage is tcGen environment,
    # so the atlas sample is not the coil. Two additive scrolls (tesla1 sawtooth,
    # electricslime sine) are the arc. cabletest2 is a dark alpha cable; adding
    # it does not paint the black card the opaque albedo did.
    mat = new_material("M_Q3Tesla")
    set_surface(mat, unreal.BlendMode.BLEND_ADDITIVE, unreal.MaterialShadingModel.MSM_UNLIT, False)
    uv = expr(mat, unreal.MaterialExpressionTextureCoordinate, -1500, 0)
    time = expr(mat, unreal.MaterialExpressionTime, -1500, 180)
    pos = expr(mat, unreal.MaterialExpressionWorldPosition, -1500, 340)
    tesla_uv = custom_node(
        mat,
        unreal.CustomMaterialOutputType.CMOT_FLOAT2,
        "float2 st = UV * float2(1.0, 0.5);\n"
        "float3 q = float3(WorldPos.x, -WorldPos.y, WorldPos.z) / 2.54;\n"
        "float2 offsetPos = float2(q.x + q.z, q.y);\n"
        "float now = Time;\n"
        "st += 0.1 * sin(offsetPos * (6.28318530718 / 1024.0) + now * 6.28318530718);\n"
        "st += frac(float2(-1.0, -1.0) * Time);\n"
        "return st;\n",
        ("UV", "Time", "WorldPos"),
        -1100,
        -40,
    )
    link(uv, "", tesla_uv, "UV")
    link(time, "", tesla_uv, "Time")
    link(pos, "", tesla_uv, "WorldPos")
    slime_uv = custom_node(
        mat,
        unreal.CustomMaterialOutputType.CMOT_FLOAT2,
        "float2 st = UV * float2(0.5, 0.5);\n"
        "float3 q = float3(WorldPos.x, -WorldPos.y, WorldPos.z) / 2.54;\n"
        "float2 offsetPos = float2(q.x + q.z, q.y);\n"
        "st += 0.1 * sin(offsetPos * (6.28318530718 / 1024.0) + Time * 6.28318530718);\n"
        "float ang = (-180.0 * Time) * 0.01745329252;\n"
        "float cs = cos(ang);\n"
        "float sn = sin(ang);\n"
        "float s = st.x;\n"
        "float t = st.y;\n"
        "float ns = s * cs + t * (-sn) + (0.5 - 0.5 * cs + 0.5 * sn);\n"
        "float nt = s * sn + t * cs + (0.5 - 0.5 * sn - 0.5 * cs);\n"
        "st = float2(ns, nt);\n"
        "st += frac(float2(-1.0, -1.0) * Time);\n"
        "return st;\n",
        ("UV", "Time", "WorldPos"),
        -1100,
        280,
    )
    link(uv, "", slime_uv, "UV")
    link(time, "", slime_uv, "Time")
    link(pos, "", slime_uv, "WorldPos")
    cable_uv = expr(mat, unreal.MaterialExpressionTextureCoordinate, -1100, 620)

    def color_sample(name, tex, coords, x, y):
        sample = expr(mat, unreal.MaterialExpressionTextureSampleParameter2D, x, y)
        sample.set_editor_property("parameter_name", name)
        sample.set_editor_property("sampler_type", unreal.MaterialSamplerType.SAMPLERTYPE_COLOR)
        sample.set_editor_property("texture", tex)
        link(coords, "", sample, "Coordinates")
        return sample

    def rgb_mask(sample, x, y):
        node = expr(mat, unreal.MaterialExpressionComponentMask, x, y)
        node.set_editor_property("r", True)
        node.set_editor_property("g", True)
        node.set_editor_property("b", True)
        node.set_editor_property("a", False)
        link(sample, "", node, "Input")
        return node

    tesla = color_sample("Tesla", wrap_texture(import_pak_image("textures/sfx/tesla1.jpg", "T_Tesla1")), tesla_uv, -700, -40)
    slime = color_sample("Slime", wrap_texture(import_pak_image("textures/sfx/electricslime.jpg", "T_ElectricSlime")), slime_uv, -700, 280)
    cable = color_sample("Cable", wrap_texture(import_pak_image("textures/sfx/cabletest2.tga", "T_Cable")), cable_uv, -700, 560)
    arc = rgb_mask(tesla, -360, -40)
    goo = rgb_mask(slime, -360, 280)
    wire = rgb_mask(cable, -360, 520)
    glow = custom_node(
        mat,
        unreal.CustomMaterialOutputType.CMOT_FLOAT3,
        "float saw = frac(Time * 5.0);\n"
        "float sine = (sin(Time * 6.28318530718) * 0.5 + 0.5) * 0.5;\n"
        "return Tesla * saw + Slime * sine + Cable * CableA;\n",
        ("Time", "Tesla", "Slime", "Cable", "CableA"),
        -40,
        200,
    )
    link(time, "", glow, "Time")
    link(arc, "", glow, "Tesla")
    link(goo, "", glow, "Slime")
    link(wire, "", glow, "Cable")
    link(cable, "A", glow, "CableA")
    plug(glow, "", unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    finish(mat)


def make_q3_mist():
    # xdensegreyfog has no map. Those draw triangles sit on the fog plane, so
    # Quake's own fog pass gives them no alpha. A grey card there hides the pit.
    mat = new_material("M_Q3Mist")
    set_surface(mat, unreal.BlendMode.BLEND_TRANSLUCENT, unreal.MaterialShadingModel.MSM_UNLIT, False)
    plug(const3(mat, 0.7, 0.7, 0.7, -200, 0), "", unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    plug(const1(mat, 0.0, -200, 180), "", unreal.MaterialProperty.MP_OPACITY)
    finish(mat)


def pickup_coords(mat):
    # Quake tcGen environment, then scale, rotate, and scroll. UseEnv 0 keeps
    # the MD3 uv. The picture flips Y, so the sphere s uses the opposite axis.
    uv = expr(mat, unreal.MaterialExpressionTextureCoordinate, -1600, 0)
    time = expr(mat, unreal.MaterialExpressionTime, -1600, 160)
    camera = expr(mat, unreal.MaterialExpressionCameraPositionWS, -1600, 320)
    world = expr(mat, unreal.MaterialExpressionWorldPosition, -1600, 480)
    normal = expr(mat, unreal.MaterialExpressionVertexNormalWS, -1600, 640)
    use_env = scalar_param(mat, "UseEnv", 0.0, -1600, 820)
    scroll_s = scalar_param(mat, "ScrollS", 0.0, -1600, 940)
    scroll_t = scalar_param(mat, "ScrollT", 0.0, -1600, 1060)
    rotate = scalar_param(mat, "Rotate", 0.0, -1600, 1180)
    scale_s = scalar_param(mat, "ScaleS", 1.0, -1600, 1300)
    scale_t = scalar_param(mat, "ScaleT", 1.0, -1600, 1420)
    node = custom_node(
        mat,
        unreal.CustomMaterialOutputType.CMOT_FLOAT2,
        "float2 st = UV;\n"
        "if (UseEnv > 0.5) {\n"
        "    float3 viewer = Camera - World;\n"
        "    float len2 = dot(viewer, viewer);\n"
        "    if (len2 < 1e-8) viewer = float3(0.0, 0.0, 1.0);\n"
        "    else viewer *= rsqrt(len2);\n"
        "    float d = dot(Normal, viewer);\n"
        "    float3 reflected = Normal * (2.0 * d) - viewer;\n"
        "    st = float2(0.5 - reflected.y * 0.5, 0.5 - reflected.z * 0.5);\n"
        "}\n"
        "st *= float2(ScaleS, ScaleT);\n"
        "float ang = -Rotate * Time * 0.01745329252;\n"
        "float cs = cos(ang);\n"
        "float sn = sin(ang);\n"
        "float s = st.x;\n"
        "float t = st.y;\n"
        "st = float2(\n"
        "    s * cs + t * (-sn) + (0.5 - 0.5 * cs + 0.5 * sn),\n"
        "    s * sn + t * cs + (0.5 - 0.5 * sn - 0.5 * cs));\n"
        "st += frac(float2(ScrollS * Time, ScrollT * Time));\n"
        "return st;\n",
        ("UV", "Time", "Camera", "World", "Normal", "UseEnv", "ScrollS", "ScrollT", "Rotate", "ScaleS", "ScaleT"),
        -980,
        480,
    )
    link(uv, "", node, "UV")
    link(time, "", node, "Time")
    link(camera, "", node, "Camera")
    link(world, "", node, "World")
    link(normal, "", node, "Normal")
    link(use_env, "", node, "UseEnv")
    link(scroll_s, "", node, "ScrollS")
    link(scroll_t, "", node, "ScrollT")
    link(rotate, "", node, "Rotate")
    link(scale_s, "", node, "ScaleS")
    link(scale_t, "", node, "ScaleT")
    return node


def make_pickup(name, blend):
    # Full bright. The flame material clips mid tones, which kills a glow
    # that is a whole environment map rather than a hot core.
    mat = new_material(name)
    set_surface(mat, blend, unreal.MaterialShadingModel.MSM_UNLIT, False)
    tex = albedo(mat, False, -520, 0)
    link(pickup_coords(mat), "", tex, "Coordinates")
    # Default white. The spawn column sets Tint to the entity fade.
    tint = expr(mat, unreal.MaterialExpressionVectorParameter, -520, 240)
    tint.set_editor_property("parameter_name", "Tint")
    tint.set_editor_property("default_value", unreal.LinearColor(1.0, 1.0, 1.0, 1.0))
    prod = expr(mat, unreal.MaterialExpressionMultiply, -200, 80)
    link(tex, "", prod, "A")
    link(tint, "", prod, "B")
    rgb = expr(mat, unreal.MaterialExpressionComponentMask, -20, 40)
    rgb.set_editor_property("r", True)
    rgb.set_editor_property("g", True)
    rgb.set_editor_property("b", True)
    rgb.set_editor_property("a", False)
    link(prod, "", rgb, "Input")
    plug(rgb, "", unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    if blend == unreal.BlendMode.BLEND_TRANSLUCENT:
        plug(tex, "A", unreal.MaterialProperty.MP_OPACITY)
    finish(mat)


def pickup_only():
    make_pickup("M_PickupSolid", unreal.BlendMode.BLEND_OPAQUE)
    make_pickup("M_PickupAdd", unreal.BlendMode.BLEND_ADDITIVE)
    make_pickup("M_PickupAlpha", unreal.BlendMode.BLEND_TRANSLUCENT)
    print("IMPORT pickup materials")


def main():
    make_q3_lightmap()
    make_lit_vertex()
    make_lit_color()
    make_view_flat()
    make_fx_vertex("M_FxAdd", unreal.BlendMode.BLEND_ADDITIVE)
    make_fx_vertex("M_FxBlend", unreal.BlendMode.BLEND_TRANSLUCENT)
    make_skin()
    make_view_skin()
    make_add_linear()
    make_add_flame()
    make_fx_texture("M_FxTexAdd", unreal.BlendMode.BLEND_ADDITIVE)
    make_fx_texture("M_FxTexBlend", unreal.BlendMode.BLEND_TRANSLUCENT)
    make_fog_distance()
    make_lava()
    make_banner()
    make_fire_sheet(import_firegorre())
    make_flame([import_pak_image("textures/sfx/flame{0}.jpg".format(i), "T_Flame{0}".format(i)) for i in range(1, 9)])
    make_screen([
        import_pak_image("textures/sfx/compscreen/letters{0}.tga".format(i), "T_Letters{0}".format(i))
        for i in range(1, 5)
    ] + [import_pak_image("textures/sfx/compscreen/letters5.jpg", "T_Letters5")])
    make_conduit(
        import_pak_image("textures/sfx/x_conduit2.jpg", "T_Conduit2"),
        import_pak_image("textures/sfx/x_conduit3.jpg", "T_Conduit3"),
    )
    make_scroll("M_SkyScroll", unreal.BlendMode.BLEND_OPAQUE, 0.02, 0.01, False)
    make_scroll("M_ScrollBlend", unreal.BlendMode.BLEND_TRANSLUCENT, 0.08, 0.03, False)
    make_scroll("M_ScrollAdd", unreal.BlendMode.BLEND_ADDITIVE, 0.08, 0.03, False)
    print("IMPORT spike materials")


def conduit_only():
    make_conduit(
        import_pak_image("textures/sfx/x_conduit2.jpg", "T_Conduit2"),
        import_pak_image("textures/sfx/x_conduit3.jpg", "T_Conduit3"),
    )
    mesh = unreal.EditorAssetLibrary.load_asset("/Game/Porter/q3dm6/q3dm6/StaticMeshes/model0_blend")
    if mesh is None:
        fail("q3dm6 blend mesh is missing")
    print("IMPORT q3dm6 blend tris {0}".format(mesh.get_num_triangles(0)))
    slot = 0
    while slot < 80:
        try:
            mat = mesh.get_material(slot)
        except Exception:
            break
        if mat is None:
            break
        name = mat.get_name()
        if "conduit" in name:
            print("IMPORT q3dm6 blend slot {0} {1}".format(slot, name))
        slot += 1
    print("IMPORT q3dm6 blend slots {0}".format(slot))


def fire_only():
    make_fire_sheet(import_firegorre())


def glow_only():
    make_q3_glow()


def mark_only():
    make_mark()
    make_mark_energy()


def door_only():
    ring = import_pak_image("textures/gothic_block/blocks18cgeomtrn2.tga", "T_DoorRing")
    if ring is not None:
        ring.set_editor_property("srgb", True)
        if not unreal.EditorAssetLibrary.save_loaded_asset(ring):
            fail("could not save T_DoorRing")
    make_kill_door(ring)


if __name__ == "__main__":
    import os
    only = os.environ.get("IOQ3_SPIKE_ONLY")
    if only == "conduit":
        conduit_only()
    elif only == "fire":
        fire_only()
    elif only == "glow":
        glow_only()
    elif only == "mark":
        mark_only()
    elif only == "door":
        door_only()
    elif only == "pickup":
        pickup_only()
    elif only == "fix":
        mark_only()
        door_only()
    else:
        main()
