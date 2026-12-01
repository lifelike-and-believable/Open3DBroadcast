# Copyright 2026 Lifelike & Believable. All Rights Reserved.
"""Builds the Video over MoQ sample map in the Open3DBroadcast plugin's Content folder.

Run in the UE 5.7 editor (it needs the built ProjectSandboxEditor binaries):

  UnrealEditor-Cmd.exe <repo>/ProjectSandbox/ProjectSandbox.uproject -unattended -nosplash -nullrhi
      -ExecutePythonScript=<repo>/Build/Scripts/editor/make_video_over_moq_sample.py

It creates, under /Open3DBroadcast/Samples/Video:
  RT_VideoOverMoQ_Source     render target the sender encodes
  M_VideoOverMoQ_Screen      unlit material with a "VideoTexture" texture parameter
  MI_VideoOverMoQ_Screen     instance of it for the receiver's screen
  BP_VideoOverMoQ_Spinner    rotating engine basic shapes (the moving subject)
  BP_VideoOverMoQ_Sender     O3D Sender (MoQ, no relay URL or token) + O3D Sender Video Capture
  BP_VideoOverMoQ_Receiver   O3D Remote Video + a screen plane
  VideoOverMoQ               the level

Python cannot create Blueprint graph nodes, so BP_VideoOverMoQ_Receiver's event graph (bind
OnVideoTextureChanged and set the screen's "VideoTexture" parameter) is pasted from
video_over_moq_receiver_graph.t3d in the Blueprint editor afterwards; see that file.
The script is not shipped in the plugin (Fab packages may not contain Python files).
"""

import unreal

ROOT = "/Open3DBroadcast/Samples/Video"
LEVEL = ROOT + "/VideoOverMoQ"
PARAM = "VideoTexture"
STREAM_LABEL = "video"
SUBJECT = "VideoOverMoQ"

asset_tools = unreal.AssetToolsHelpers.get_asset_tools()
eal = unreal.EditorAssetLibrary
sds = unreal.get_engine_subsystem(unreal.SubobjectDataSubsystem)
sdl = unreal.SubobjectDataBlueprintFunctionLibrary


def log(msg):
    unreal.log("[VideoOverMoQSample] " + msg)


def fresh(name):
    path = ROOT + "/" + name
    if eal.does_asset_exist(path):
        eal.delete_asset(path)
    return name


def load(path):
    obj = unreal.load_asset(path)
    if obj is None:
        raise RuntimeError("missing asset " + path)
    return obj


# --- Render target --------------------------------------------------------------------------
def make_render_target():
    rt = asset_tools.create_asset(fresh("RT_VideoOverMoQ_Source"), ROOT, unreal.TextureRenderTarget2D,
                                  unreal.TextureRenderTargetFactoryNew())
    rt.set_editor_property("size_x", 1280)
    rt.set_editor_property("size_y", 720)
    rt.set_editor_property("render_target_format", unreal.TextureRenderTargetFormat.RTF_RGBA8)
    rt.set_editor_property("clear_color", unreal.LinearColor(0.02, 0.02, 0.03, 1.0))
    eal.save_loaded_asset(rt)
    return rt


# --- Screen material ------------------------------------------------------------------------
def make_screen_material():
    mel = unreal.MaterialEditingLibrary
    mat = asset_tools.create_asset(fresh("M_VideoOverMoQ_Screen"), ROOT, unreal.Material, unreal.MaterialFactoryNew())
    mat.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_UNLIT)
    tex = mel.create_material_expression(mat, unreal.MaterialExpressionTextureSampleParameter2D, -400, 0)
    tex.set_editor_property("parameter_name", PARAM)
    default_tex = unreal.load_asset("/Engine/EngineResources/Black")
    if default_tex:
        tex.set_editor_property("texture", default_tex)
    mel.connect_material_property(tex, "RGB", unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    mel.recompile_material(mat)
    eal.save_loaded_asset(mat)

    mi = asset_tools.create_asset(fresh("MI_VideoOverMoQ_Screen"), ROOT, unreal.MaterialInstanceConstant,
                                  unreal.MaterialInstanceConstantFactoryNew())
    mi.set_editor_property("parent", mat)
    eal.save_loaded_asset(mi)
    return mi


# --- Blueprint helpers ----------------------------------------------------------------------
def make_actor_bp(name):
    factory = unreal.BlueprintFactory()
    factory.set_editor_property("parent_class", unreal.Actor)
    return asset_tools.create_asset(fresh(name), ROOT, unreal.Blueprint, factory)


def add_component(bp, cls, var_name, parent=None):
    handles = sds.k2_gather_subobject_data_for_blueprint(bp)
    parent = parent or handles[0]
    params = unreal.AddNewSubobjectParams(parent_handle=parent, new_class=cls, blueprint_context=bp)
    handle, fail = sds.add_new_subobject(params)
    if not fail.is_empty():
        raise RuntimeError("add %s to %s failed: %s" % (var_name, bp.get_name(), fail))
    sds.rename_subobject(handle, unreal.Text(var_name))
    return handle, sdl.get_object(sdl.get_data(handle))


def finish_bp(bp):
    unreal.BlueprintEditorLibrary.compile_blueprint(bp)
    eal.save_loaded_asset(bp)


# --- Spinner (the moving subject) -----------------------------------------------------------
def make_spinner():
    bp = make_actor_bp("BP_VideoOverMoQ_Spinner")
    shape_mat = load("/Engine/BasicShapes/BasicShapeMaterial")
    _, cube = add_component(bp, unreal.StaticMeshComponent, "Cube")
    cube.set_editor_property("static_mesh", load("/Engine/BasicShapes/Cube"))
    cube.set_material(0, shape_mat)
    _, cone = add_component(bp, unreal.StaticMeshComponent, "Cone")
    cone.set_editor_property("static_mesh", load("/Engine/BasicShapes/Cone"))
    cone.set_material(0, shape_mat)
    cone.set_editor_property("relative_location", unreal.Vector(0, 0, 100))
    cone.set_editor_property("relative_scale3d", unreal.Vector(0.6, 0.6, 0.6))
    _, ball = add_component(bp, unreal.StaticMeshComponent, "Sphere")
    ball.set_editor_property("static_mesh", load("/Engine/BasicShapes/Sphere"))
    ball.set_material(0, shape_mat)
    ball.set_editor_property("relative_location", unreal.Vector(90, 0, 0))
    ball.set_editor_property("relative_scale3d", unreal.Vector(0.4, 0.4, 0.4))
    _, rot = add_component(bp, unreal.RotatingMovementComponent, "Rotation")
    rot.set_editor_property("rotation_rate", unreal.Rotator(roll=30.0, pitch=0.0, yaw=90.0))
    finish_bp(bp)
    return bp


# --- Sender ---------------------------------------------------------------------------------
def make_sender(rt):
    bp = make_actor_bp("BP_VideoOverMoQ_Sender")
    _, sender = add_component(bp, unreal.O3DSenderComponent, "O3DSender")
    # MoQ transport, started by the component. No relay URL or token is stored: set the relay in
    # the component's Transport section and the token with Set Transport Secret.
    sender.set_editor_property("transport_name", "moq")
    sender.set_editor_property("auto_create_transport", True)
    # There is no skeletal mesh on this actor; control-only lets the sender (and its transport)
    # start so the video capture component has a sender to publish through.
    sender.set_editor_property("allow_control_only", True)
    sender.set_editor_property("subject_name", SUBJECT)

    _, video = add_component(bp, unreal.O3DSenderVideoCaptureComponent, "O3DVideoCapture")
    video.set_editor_property("source_texture", rt)
    video.set_editor_property("codec", unreal.O3DVideoCaptureCodec.H264)
    video.set_editor_property("target_frame_rate", 30.0)
    video.set_editor_property("bitrate_kbps", 6000)
    video.set_editor_property("stream_label", STREAM_LABEL)
    finish_bp(bp)
    return bp


# --- Receiver (graph pasted afterwards) -----------------------------------------------------
def make_receiver(mi):
    bp = make_actor_bp("BP_VideoOverMoQ_Receiver")
    _, screen = add_component(bp, unreal.StaticMeshComponent, "Screen")
    screen.set_editor_property("static_mesh", load("/Engine/BasicShapes/Plane"))
    screen.set_material(0, mi)
    # The plane lies in XY facing +Z; pitch 90 stands it up facing -X (towards the player start).
    # After the pitch, local X is vertical and local Y horizontal: 3.6 x 6.4 m is 16:9.
    screen.set_editor_property("relative_rotation", unreal.Rotator(roll=0.0, pitch=90.0, yaw=0.0))
    screen.set_editor_property("relative_scale3d", unreal.Vector(3.6, 6.4, 1.0))
    screen.set_editor_property("cast_shadow", False)
    _, remote = add_component(bp, unreal.O3DRemoteVideoComponent, "RemoteVideo")
    # Empty filters: the first video stream on the default context is shown.
    remote.set_editor_property("stream_label_filter", "")
    remote.set_editor_property("subject_name_filter", "")
    finish_bp(bp)
    return bp


# --- Level ----------------------------------------------------------------------------------
def spawn(cls_or_bp, loc, rot=None, label=None):
    eas = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
    cls = cls_or_bp.generated_class() if isinstance(cls_or_bp, unreal.Blueprint) else cls_or_bp
    actor = eas.spawn_actor_from_class(cls, loc, rot or unreal.Rotator(0, 0, 0))
    if label:
        actor.set_actor_label(label)
    return actor


def text(label, msg, loc, size=18.0, color=unreal.Color(255, 255, 255, 255)):
    actor = spawn(unreal.TextRenderActor, loc, unreal.Rotator(roll=0.0, pitch=0.0, yaw=180.0), label)
    comp = actor.text_render
    comp.set_editor_property("text", unreal.Text(msg))
    comp.set_editor_property("world_size", size)
    comp.set_editor_property("horizontal_alignment", unreal.HorizTextAligment.EHTA_CENTER)
    comp.set_editor_property("text_render_color", color)
    return actor


def make_level(rt, spinner_bp, sender_bp, receiver_bp):
    les = unreal.get_editor_subsystem(unreal.LevelEditorSubsystem)
    if eal.does_asset_exist(LEVEL):
        eal.delete_asset(LEVEL)
    try:
        ok = les.new_level(LEVEL, False)
    except TypeError:
        ok = les.new_level(LEVEL)
    if not ok:
        raise RuntimeError("new_level failed")

    # Lighting and a floor.
    spawn(unreal.DirectionalLight, unreal.Vector(0, 0, 800), unreal.Rotator(roll=0.0, pitch=-45.0, yaw=-30.0), "Sun")
    sky = spawn(unreal.SkyLight, unreal.Vector(0, 0, 900), None, "SkyLight")
    sky.light_component.set_editor_property("intensity", 1.0)
    spawn(unreal.SkyAtmosphere, unreal.Vector(0, 0, 0), None, "SkyAtmosphere")
    spawn(unreal.ExponentialHeightFog, unreal.Vector(0, 0, 0), None, "HeightFog")
    floor = spawn(unreal.StaticMeshActor, unreal.Vector(0, 0, 0), None, "Floor")
    floor.static_mesh_component.set_static_mesh(load("/Engine/BasicShapes/Plane"))
    floor.static_mesh_component.set_material(0, load("/Engine/BasicShapes/BasicShapeMaterial"))
    floor.set_actor_scale3d(unreal.Vector(40, 40, 1))

    # Sender side (left, Y < 0): the spinner, the scene capture looking at it, the sender actor.
    spawn(spinner_bp, unreal.Vector(0, -600, 150), None, "Spinner")
    cap = spawn(unreal.SceneCapture2D, unreal.Vector(-450, -600, 200), unreal.Rotator(roll=0.0, pitch=-5.0, yaw=0.0),
                "SceneCapture_VideoSource")
    cc = cap.capture_component2d
    cc.set_editor_property("texture_target", rt)
    cc.set_editor_property("capture_source", unreal.SceneCaptureSource.SCS_FINAL_COLOR_LDR)
    cc.set_editor_property("fov_angle", 60.0)
    spawn(sender_bp, unreal.Vector(-450, -600, 50), None, "VideoSender")

    # Receiver side (right, Y > 0): the screen faces -X.
    spawn(receiver_bp, unreal.Vector(0, 650, 230), None, "VideoReceiver")

    # Notes (they face -X, readable from the default camera).
    text("Note_Title", "Open3DBroadcast: Video over MoQ (Experimental)", unreal.Vector(0, 0, 640), 60.0)
    text("Note_Sender",
         "SENDER: BP_VideoOverMoQ_Sender encodes RT_VideoOverMoQ_Source (H.264, 30 fps, 6000 kbps, label \"video\")\n"
         "Set the MoQ relay URL on its O3D Sender (Transport section) and the token with Set Transport Secret.",
         unreal.Vector(0, -600, 470), 24.0)
    text("Note_Receiver",
         "RECEIVER: add an Open3DBroadcast Live Link source on MoQ (same relay) and tick\n"
         "Enable Video (Experimental) in its Live Link MoQ source settings, or no video arrives.",
         unreal.Vector(0, 650, 470), 24.0, unreal.Color(255, 220, 64, 255))

    # Viewer start.
    spawn(unreal.PlayerStart, unreal.Vector(-1400, 0, 200), None, "PlayerStart")

    les.save_current_level()


def main():
    rt = make_render_target()
    mi = make_screen_material()
    spinner = make_spinner()
    sender = make_sender(rt)
    receiver = make_receiver(mi)
    make_level(rt, spinner, sender, receiver)
    log("done")


main()
