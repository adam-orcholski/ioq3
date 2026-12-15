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


def make_fog_distance():
    # Opacity is how far the wall is, divided by fogparms depth.
    # The cube stays hidden. This tints the view while the camera is inside.
    mat = new_material("M_FogDistance")
    mat.set_editor_property("material_domain", unreal.MaterialDomain.MD_POST_PROCESS)
    mat.set_editor_property("blendable_location", unreal.BlendableLocation.BL_SCENE_COLOR_AFTER_TONEMAPPING)
    mat.set_editor_property("blend_mode", unreal.BlendMode.BLEND_TRANSLUCENT)
    mat.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_UNLIT)
    depth = expr(mat, unreal.MaterialExpressionSceneDepth, -700, 0)
    scale = expr(mat, unreal.MaterialExpressionScalarParameter, -700, 160)
    scale.set_editor_property("parameter_name", "Depth")
    scale.set_editor_property("default_value", 4318.0)
    div = expr(mat, unreal.MaterialExpressionDivide, -420, 40)
    link(depth, "", div, "A")
    link(scale, "", div, "B")
    sat = expr(mat, unreal.MaterialExpressionSaturate, -200, 40)
    link(div, "", sat, "Input")
    plug(sat, "", unreal.MaterialProperty.MP_OPACITY)
    plug(color_param(mat, -400, 220), "", unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    finish(mat)


def make_scroll(name, blend, speed_x, speed_y, disable_depth):
    mat = new_material(name)
    set_surface(mat, blend, unreal.MaterialShadingModel.MSM_UNLIT, disable_depth)
    tex = albedo(mat, False, -600, 0)
    pan = expr(mat, unreal.MaterialExpressionPanner, -900, 160)
    pan.set_editor_property("speed_x", speed_x)
    pan.set_editor_property("speed_y", speed_y)
    link(pan, "", tex, "Coordinates")
    plug(tex, "", unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    finish(mat)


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


def main():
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
    make_scroll("M_SkyScroll", unreal.BlendMode.BLEND_OPAQUE, 0.02, 0.01, False)
    make_scroll("M_ScrollBlend", unreal.BlendMode.BLEND_TRANSLUCENT, 0.08, 0.03, False)
    make_scroll("M_ScrollAdd", unreal.BlendMode.BLEND_ADDITIVE, 0.08, 0.03, False)
    print("IMPORT spike materials")


if __name__ == "__main__":
    main()
