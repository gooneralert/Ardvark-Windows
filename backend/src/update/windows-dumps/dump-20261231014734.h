/* ==============================================================
 *  Dump Version   : 1.0
 *  Dump Date      : 2026-12-31 01:47:34
 *  Roblox Version : version-dad5a61e875c45b3
 *  Time Taken     : 16359 ms
 * ============================================================== */
#pragma once

#include <cstdint>
#include <string>

namespace Offsets {
    inline std::string ClientVersion = "version-dad5a61e875c45b3";

    namespace LuaState {
         inline constexpr uintptr_t Global = 0x20;
    }

    namespace LuauGlobal {
         inline constexpr uintptr_t gcpause = 0x60;
         inline constexpr uintptr_t gcstepmul = 0x64;
         inline constexpr uintptr_t gcstepsize = 0x68;
         inline constexpr uintptr_t mainthread = 0x1e8;
         inline constexpr uintptr_t GCthreshold = 0x0;
         inline constexpr uintptr_t totalbytes = 0x8;
         inline constexpr uintptr_t gcstate = 0x11;
         inline constexpr uintptr_t currentwhite = 0x12;
         inline constexpr uintptr_t gray = 0x18;
         inline constexpr uintptr_t weak = 0x20;
         inline constexpr uintptr_t grayagain = 0x28;
         inline constexpr uintptr_t strt_size = 0x40;
         inline constexpr uintptr_t strt_hash = 0x48;
         inline constexpr uintptr_t gcopages = 0x1b8;
         inline constexpr uintptr_t gcopages_large = 0x4b0;
         inline constexpr uintptr_t gcopages_domains = 0x2f00;
         inline constexpr uintptr_t gcopages_domain_stride = 0x150;
         inline constexpr uintptr_t gcopages_domain_count = 0x8;
         inline constexpr uintptr_t page_next_all = 0x8;
         inline constexpr uintptr_t page_next_free = 0x18;
         inline constexpr uintptr_t dummynode = 0x6c1d1e0;
    }

    namespace ScriptContext {
         inline constexpr uintptr_t LuaState = 0x438;
         inline constexpr uintptr_t LuaState2 = 0x438;
         inline constexpr uintptr_t LuaStateMain = 0x438;
         inline constexpr uintptr_t LuaStateAlt = 0x758;
         inline constexpr uintptr_t LuaStateCore = 0x758;
         inline constexpr uintptr_t RequireBypass = 0xb58;
    }

    namespace LuauObject {
         inline constexpr uintptr_t page_next = 0x8;
         inline constexpr uintptr_t page_size = 0x20;
         inline constexpr uintptr_t page_block = 0x24;
         inline constexpr uintptr_t page_data = 0x40;
         inline constexpr uintptr_t tt = 0x0;
         inline constexpr uintptr_t marked = 0x2;
         inline constexpr uintptr_t memcat = 0x1;
         inline constexpr uintptr_t table_node = 0x20;
         inline constexpr uintptr_t table_gclist = 0x18;
         inline constexpr uintptr_t table_lsz = 0x4;
         inline constexpr uintptr_t table_sizearray = 0x8;
         inline constexpr uintptr_t table_array = 0x28;
         inline constexpr uintptr_t tv_tt = 0xc;
         inline constexpr uintptr_t node_keytt = 0x1c;
         inline constexpr uintptr_t node_key = 0x10;
         inline constexpr uintptr_t node_size = 0x20;
         inline constexpr uintptr_t string_len = 0x14;
         inline constexpr uintptr_t string_data = 0x18;
    }

    namespace RobloxString {
         inline constexpr uintptr_t Size = 0x10;
         inline constexpr uintptr_t SsoCapacity = 0xf;
    }

    namespace Instance {
         inline constexpr uintptr_t ClassName = 0x8;
         inline constexpr uintptr_t ClassDescriptor = 0x18;
         inline constexpr uintptr_t Parent = 0x60;
         inline constexpr uintptr_t NameContainer = 0x68;
         inline constexpr uintptr_t Name = 0x0;
         inline constexpr uintptr_t ChildrenStart = 0x70;
         inline constexpr uintptr_t ChildrenEnd = 0x8;
         inline constexpr uintptr_t ChildrenStride = 0x10;
         inline constexpr uintptr_t This = 0x8;
         inline constexpr uintptr_t Ctrl = 0x10;
         inline constexpr uintptr_t New = 0x20c32b0;
         inline constexpr uintptr_t FromExisting = 0x20c4030;
         inline constexpr uintptr_t SetParent = 0x1dfa930;
         inline constexpr uintptr_t Destroy = 0x15420f0;
    }

    namespace Reflection {
         inline constexpr uintptr_t ClassBase = 0x1b8;
         inline constexpr uintptr_t DescName = 0x8;
         inline constexpr uintptr_t DescOwner = 0x30;
         inline constexpr uintptr_t PropAccessor = 0xb8;
         inline constexpr uintptr_t PropAccessorAlt = 0xc0;
         inline constexpr uintptr_t AccessorGet = 0x18;
         inline constexpr uintptr_t AccessorSet = 0x20;
         inline constexpr uintptr_t BoundFn = 0xb0;
         inline constexpr uintptr_t FuncAdjust = 0xb8;
         inline constexpr uintptr_t TupleCtrlVtable = 0x7434040;
         inline constexpr uintptr_t CreatorTable = 0x9381ae8;
         inline constexpr uintptr_t TableStart = 0x0;
         inline constexpr uintptr_t TableEnd = 0x8;
         inline constexpr uintptr_t TableStride = 0x10;
         inline constexpr uintptr_t EntryValue = 0x8;
    }

    namespace DeviceD3D11Gfx {
         inline constexpr uintptr_t VTableRva = 0x75b4bf0;
         inline constexpr uintptr_t SwapChainPtr = 0x80;
         inline constexpr uintptr_t DevicePtr = 0x198;
         inline constexpr uintptr_t ContextObj = 0x1f0;
         inline constexpr uintptr_t ContextPtr = 0x1a0;
    }

    namespace DeviceContextD3D11 {
         inline constexpr uintptr_t VTableRva = 0x75b4dd0;
         inline constexpr uintptr_t CtxPtr = 0x18;
         inline constexpr uintptr_t SetProgramSlot = 0xa;
         inline constexpr uintptr_t SetProgramPsRet = 0x3317084;
         inline constexpr uintptr_t SetProgramCallerStep = 0x40;
         inline constexpr uintptr_t DrawSlot = 0x1c;
         inline constexpr uintptr_t DrawByDescSlot = 0x1b;
    }

    namespace GeometryD3D11 {
         inline constexpr uintptr_t VTableRva = 0x75b5148;
    }

    namespace FastCluster {
         inline constexpr uintptr_t VTableRva = 0x7619548;
         inline constexpr uintptr_t SubVTableRva = 0x7619688;
         inline constexpr uintptr_t Subobject = 0x1c0;
         inline constexpr uintptr_t EntityBegin = 0x178;
         inline constexpr uintptr_t EntityEnd = 0x180;
    }

    namespace FastClusterBinding {
         inline constexpr uintptr_t VTableRva = 0x761a4d0;
         inline constexpr uintptr_t Owner = 0x60;
    }

    namespace PartCluster {
         inline constexpr uintptr_t VTableRva = 0x76182f8;
         inline constexpr uintptr_t Cluster = 0x68;
         inline constexpr uintptr_t Update = 0x437c640;
    }

    namespace FastClusterEntity {
         inline constexpr uintptr_t VTableRva = 0x761a5b0;
         inline constexpr uintptr_t RenderQueueId = 0x10;
         inline constexpr uintptr_t TechniqueArrayPtr = 0x70;
         inline constexpr uintptr_t PrimitiveIndexArrayPtr = 0x80;
         inline constexpr uintptr_t ContextPtr = 0x8;
         inline constexpr uintptr_t BBoxMaxX = 0xa4;
         inline constexpr uintptr_t BBoxMinX = 0x98;
         inline constexpr uintptr_t BBoxMaxY = 0xa8;
         inline constexpr uintptr_t BBoxMinY = 0x9c;
         inline constexpr uintptr_t BBoxMaxZ = 0xac;
         inline constexpr uintptr_t BBoxMinZ = 0xa0;
         inline constexpr uintptr_t PrimitiveIndexArrayEnd = 0x88;
         inline constexpr uintptr_t MaterialPtr = 0x20;
         inline constexpr uintptr_t DecalMaterialPtr = 0x48;
         inline constexpr uintptr_t AlphaByte = 0x14;
         inline constexpr uintptr_t RenderQueueAlwaysOnTop = 0xd;
    }

    namespace PreRenderJob {
         inline constexpr uintptr_t Vtable = 0x7531410;
    }

    namespace VisualEngine {
         inline constexpr uintptr_t Pointer = 0x8e898f8;
         inline constexpr uintptr_t RenderView = 0xc50;
         inline constexpr uintptr_t FakeDataModel = 0xaf0;
         inline constexpr uintptr_t Dimensions = 0xb10;
         inline constexpr uintptr_t ViewMatrix = 0x1b0;
    }

    namespace RenderView {
         inline constexpr uintptr_t DeviceD3D11 = 0x10;
         inline constexpr uintptr_t VisualEngine = 0x20;
         inline constexpr uintptr_t SkyboxValid = 0x28d;
    }

    namespace FakeDataModel {
         inline constexpr uintptr_t Pointer = 0x940f410;
         inline constexpr uintptr_t RealDataModel = 0x1f8;
    }

    namespace DataModel {
         inline constexpr uintptr_t Workspace = 0x168;
         inline constexpr uintptr_t CreatorId = 0x198;
         inline constexpr uintptr_t GameId = 0x1a0;
         inline constexpr uintptr_t JobId = 0x108;
         inline constexpr uintptr_t PlaceId = 0x1a8;
         inline constexpr uintptr_t ServerIP = 0x5d0;
         inline constexpr uintptr_t ToRenderView1 = 0x1e0;
         inline constexpr uintptr_t ToRenderView2 = 0x8;
         inline constexpr uintptr_t ToRenderView3 = 0x28;
    }

    namespace Workspace {
         inline constexpr uintptr_t CurrentCamera = 0x4d0;
         inline constexpr uintptr_t World = 0x430;
    }

    namespace Players {
         inline constexpr uintptr_t LocalPlayer = 0x118;
    }

    namespace Player {
         inline constexpr uintptr_t LocalPlayer = 0x118;
         inline constexpr uintptr_t Character = 0x2d0;
         inline constexpr uintptr_t ModelInstance = 0x2d0;
         inline constexpr uintptr_t AccountAge = 0x394;
         inline constexpr uintptr_t DisplayName = 0x120;
         inline constexpr uintptr_t HealthDisplayDistance = 0x3d0;
         inline constexpr uintptr_t LocaleId = 0x790;
         inline constexpr uintptr_t NameDisplayDistance = 0x3e0;
         inline constexpr uintptr_t TeamColor = 0x3ec;
         inline constexpr uintptr_t MaxZoomDistance = 0x3a0;
         inline constexpr uintptr_t MinZoomDistance = 0x3a4;
         inline constexpr uintptr_t Team = 0x310;
    }

    namespace BasePart {
         inline constexpr uintptr_t Primitive = 0x178;
         inline constexpr uintptr_t ClusterNode = 0x180;
         inline constexpr uintptr_t CastShadow = 0x120;
         inline constexpr uintptr_t Locked = 0x121;
         inline constexpr uintptr_t Massless = 0x122;
         inline constexpr uintptr_t Reflectance = 0xf4;
         inline constexpr uintptr_t Transparency = 0x118;
         inline constexpr uintptr_t Color3 = 0x11c;
         inline constexpr uintptr_t Shape = 0x1c0;
    }

    namespace Humanoid {
         inline constexpr uintptr_t HumanoidState = 0x8a8;
         inline constexpr uintptr_t HumanoidRootPart = 0x460;
         inline constexpr uintptr_t AutoJumpEnabled = 0x1cc;
         inline constexpr uintptr_t AutomaticScalingEnabled = 0x1ce;
         inline constexpr uintptr_t AutoRotate = 0x1cd;
         inline constexpr uintptr_t BreakJointsOnDeath = 0x1d0;
         inline constexpr uintptr_t CameraOffset = 0x110;
         inline constexpr uintptr_t DisplayDistanceType = 0x174;
         inline constexpr uintptr_t DisplayName = 0xa0;
         inline constexpr uintptr_t EvaluateStateMachine = 0x1d1;
         inline constexpr uintptr_t HealthDisplayDistance = 0x17c;
         inline constexpr uintptr_t HealthDisplayType = 0x180;
         inline constexpr uintptr_t HipHeight = 0x188;
         inline constexpr uintptr_t Jump = 0x1d4;
         inline constexpr uintptr_t JumpHeight = 0x198;
         inline constexpr uintptr_t JumpPower = 0x19c;
         inline constexpr uintptr_t MaxHealth = 0x1a0;
         inline constexpr uintptr_t MaxSlopeAngle = 0x1a4;
         inline constexpr uintptr_t MoveDirection = 0x134;
         inline constexpr uintptr_t NameDisplayDistance = 0x1a8;
         inline constexpr uintptr_t NameOcclusion = 0x1ac;
         inline constexpr uintptr_t RequiresNeck = 0x1d6;
         inline constexpr uintptr_t RigType = 0x1b8;
         inline constexpr uintptr_t SeatPart = 0xf0;
         inline constexpr uintptr_t Sit = 0x1d7;
         inline constexpr uintptr_t TargetPoint = 0x140;
         inline constexpr uintptr_t UseJumpPower = 0x1d9;
         inline constexpr uintptr_t WalkSpeed = 0x1c8;
         inline constexpr uintptr_t WalkToPoint = 0x158;
         inline constexpr uintptr_t Health = 0x184;
         inline constexpr uintptr_t Walkspeed = 0x1c8;
         inline constexpr uintptr_t MoveToPoint = 0x158;
         inline constexpr uintptr_t MoveToPart = 0x100;
         inline constexpr uintptr_t WalkspeedCheck = 0x39c;
         inline constexpr uintptr_t WalkSpeedCheck = 0x39c;
    }

    namespace Lighting {
         inline constexpr uintptr_t Sky = 0x1b8;
         inline constexpr uintptr_t Atmosphere = 0x1c8;
         inline constexpr uintptr_t Ambient = 0xb8;
         inline constexpr uintptr_t Brightness = 0x104;
         inline constexpr uintptr_t ClockTime = 0xb0;
         inline constexpr uintptr_t ColorShift_Bottom = 0xc4;
         inline constexpr uintptr_t ColorShift_Top = 0xd0;
         inline constexpr uintptr_t EnvironmentDiffuseScale = 0x108;
         inline constexpr uintptr_t EnvironmentSpecularScale = 0x10c;
         inline constexpr uintptr_t ExposureCompensation = 0x110;
         inline constexpr uintptr_t FogColor = 0xdc;
         inline constexpr uintptr_t FogEnd = 0x118;
         inline constexpr uintptr_t FogStart = 0x11c;
         inline constexpr uintptr_t GeographicLatitude = 0x120;
         inline constexpr uintptr_t GlobalShadows = 0x134;
         inline constexpr uintptr_t OutdoorAmbient = 0xe8;
         inline constexpr uintptr_t ShadowSoftness = 0x12c;
         inline constexpr uintptr_t SunPosition = 0x168;
         inline constexpr uintptr_t MoonPosition = 0x174;
         inline constexpr uintptr_t LightDirection = 0x158;
         inline constexpr uintptr_t Source = 0x164;
         inline constexpr uintptr_t LightColor = 0x14c;
         inline constexpr uintptr_t GradientTop = 0x140;
    }

    namespace MouseService {
         inline constexpr uintptr_t InputObject = 0xd8;
         inline constexpr uintptr_t InputObject2 = 0xe8;
    }

    namespace Btools {
         inline constexpr uintptr_t MouseCommandWorkspace = 0x50;
         inline constexpr uintptr_t ToolAllocationSize = 0x148;
         inline constexpr uintptr_t WorkspaceCurrentCommand = 0x8d8;
         inline constexpr uintptr_t WorkspaceCurrentRefCount = 0x8e0;
         inline constexpr uintptr_t WorkspaceStickyCommand = 0x8e8;
         inline constexpr uintptr_t WorkspaceStickyRefCount = 0x8f0;
         inline constexpr uintptr_t HammerVTable = 0x74dffc0;
         inline constexpr uintptr_t GrabVTable = 0x74e0158;
         inline constexpr uintptr_t CloneVTable = 0x74e0488;
    }

    namespace Atmosphere {
         inline constexpr uintptr_t Color = 0xa0;
         inline constexpr uintptr_t Decay = 0xac;
         inline constexpr uintptr_t Density = 0xb8;
         inline constexpr uintptr_t Glare = 0xbc;
         inline constexpr uintptr_t Haze = 0xc0;
         inline constexpr uintptr_t Offset = 0xc4;
    }

    namespace Beam {
         inline constexpr uintptr_t Attachment0 = 0x148;
         inline constexpr uintptr_t Attachment1 = 0x158;
         inline constexpr uintptr_t Brightness = 0x168;
         inline constexpr uintptr_t CurveSize0 = 0x16c;
         inline constexpr uintptr_t CurveSize1 = 0x170;
         inline constexpr uintptr_t LightEmission = 0x174;
         inline constexpr uintptr_t LightInfluence = 0x178;
         inline constexpr uintptr_t TextureLength = 0x184;
         inline constexpr uintptr_t TextureSpeed = 0x18c;
         inline constexpr uintptr_t Width0 = 0x190;
         inline constexpr uintptr_t Width1 = 0x194;
         inline constexpr uintptr_t ZOffset = 0x198;
    }

    namespace PostEffect {
         inline constexpr uintptr_t Enabled = 0x98;
    }

    namespace BloomEffect {
         inline constexpr uintptr_t Enabled = 0x98;
         inline constexpr uintptr_t Intensity = 0xa0;
         inline constexpr uintptr_t Size = 0xa4;
         inline constexpr uintptr_t Threshold = 0xa8;
    }

    namespace BlurEffect {
         inline constexpr uintptr_t Enabled = 0x98;
         inline constexpr uintptr_t Size = 0xa0;
    }

    namespace Camera {
         inline constexpr uintptr_t CameraType = 0x120;
         inline constexpr uintptr_t CFrame = 0xc0;
         inline constexpr uintptr_t FieldOfView = 0x128;
         inline constexpr uintptr_t Rotation = 0xc0;
         inline constexpr uintptr_t Position = 0xe4;
         inline constexpr uintptr_t Viewport = 0x284;
         inline constexpr uintptr_t ViewportInt16 = 0x284;
         inline constexpr uintptr_t ViewportSize = 0x2c4;
         inline constexpr uintptr_t CameraSubject = 0xb0;
    }

    namespace CharacterMesh {
         inline constexpr uintptr_t BodyPart = 0x130;
    }

    namespace ClickDetector {
         inline constexpr uintptr_t MaxActivationDistance = 0xd0;
    }

    namespace Clothing {
         inline constexpr uintptr_t Color3 = 0x108;
    }

    namespace ColorCorrectionEffect {
         inline constexpr uintptr_t Enabled = 0x98;
         inline constexpr uintptr_t TintColor = 0xd0;
         inline constexpr uintptr_t Brightness = 0xdc;
         inline constexpr uintptr_t Contrast = 0xe4;
         inline constexpr uintptr_t Saturation = 0xe8;
    }

    namespace ColorGradingEffect {
         inline constexpr uintptr_t Enabled = 0x98;
         inline constexpr uintptr_t TonemapperPreset = 0xa0;
    }

    namespace DepthOfFieldEffect {
         inline constexpr uintptr_t Enabled = 0x98;
         inline constexpr uintptr_t FarIntensity = 0xa0;
         inline constexpr uintptr_t FocusDistance = 0xa4;
         inline constexpr uintptr_t InFocusRadius = 0xa8;
         inline constexpr uintptr_t NearIntensity = 0xac;
    }

    namespace DragDetector {
         inline constexpr uintptr_t MaxActivationDistance = 0xd0;
         inline constexpr uintptr_t MaxDragAngle = 0x270;
         inline constexpr uintptr_t MaxForce = 0x274;
         inline constexpr uintptr_t MaxTorque = 0x278;
         inline constexpr uintptr_t MinDragAngle = 0x27c;
         inline constexpr uintptr_t Responsiveness = 0x288;
    }

    namespace GuiObject {
         inline constexpr uintptr_t Active = 0x340;
         inline constexpr uintptr_t AnchorPoint = 0x2f0;
         inline constexpr uintptr_t AutomaticSize = 0x2f8;
         inline constexpr uintptr_t BackgroundColor3 = 0x2d8;
         inline constexpr uintptr_t BackgroundTransparency = 0x2fc;
         inline constexpr uintptr_t BorderColor3 = 0x2e4;
         inline constexpr uintptr_t BorderMode = 0x300;
         inline constexpr uintptr_t BorderSizePixel = 0x304;
         inline constexpr uintptr_t ClipsDescendants = 0x341;
         inline constexpr uintptr_t Interactable = 0x343;
         inline constexpr uintptr_t LayoutOrder = 0x314;
         inline constexpr uintptr_t Position = 0x2a8;
         inline constexpr uintptr_t Rotation = 0x32c;
         inline constexpr uintptr_t Selectable = 0x344;
         inline constexpr uintptr_t SelectionOrder = 0x330;
         inline constexpr uintptr_t Size = 0x2c8;
         inline constexpr uintptr_t SizeConstraint = 0x338;
         inline constexpr uintptr_t Visible = 0x345;
         inline constexpr uintptr_t ZIndex = 0x33c;
    }

    namespace MeshPart {
         inline constexpr uintptr_t MeshId = 0x310;
         inline constexpr uintptr_t TextureId = 0x340;
         inline constexpr uintptr_t Texture = 0x340;
    }

    namespace Model {
         inline constexpr uintptr_t PrimaryPart = 0xc0;
    }

    namespace ParticleEmitter {
         inline constexpr uintptr_t Brightness = 0x544;
         inline constexpr uintptr_t Drag = 0x548;
         inline constexpr uintptr_t LightEmission = 0x560;
         inline constexpr uintptr_t LightInfluence = 0x564;
         inline constexpr uintptr_t Rate = 0x570;
         inline constexpr uintptr_t TimeScale = 0x584;
         inline constexpr uintptr_t VelocityInheritance = 0x588;
         inline constexpr uintptr_t ZOffset = 0x58c;
    }

    namespace Seat {
         inline constexpr uintptr_t Occupant = 0x200;
    }

    namespace Sound {
         inline constexpr uintptr_t IsPlaying = 0x118;
         inline constexpr uintptr_t Looped = 0x115;
         inline constexpr uintptr_t PlaybackSpeed = 0xfc;
         inline constexpr uintptr_t RollOffMaxDistance = 0x100;
         inline constexpr uintptr_t RollOffMinDistance = 0x104;
         inline constexpr uintptr_t Volume = 0x110;
    }

    namespace WeldConstraint {
         inline constexpr uintptr_t Part0 = 0xa0;
         inline constexpr uintptr_t Part1 = 0xb0;
    }

    namespace Sky {
         inline constexpr uintptr_t MoonAngularSize = 0x22c;
         inline constexpr uintptr_t MoonTextureId = 0xb0;
         inline constexpr uintptr_t SkyboxBk = 0xe0;
         inline constexpr uintptr_t SkyboxDn = 0x110;
         inline constexpr uintptr_t SkyboxFt = 0x140;
         inline constexpr uintptr_t SkyboxLf = 0x170;
         inline constexpr uintptr_t SkyboxOrientation = 0x220;
         inline constexpr uintptr_t SkyboxRt = 0x1a0;
         inline constexpr uintptr_t SkyboxUp = 0x1d0;
         inline constexpr uintptr_t StarCount = 0x230;
         inline constexpr uintptr_t SunAngularSize = 0x234;
         inline constexpr uintptr_t SunTextureId = 0x200;
         inline constexpr uintptr_t Setup = 0x42fc580;
         inline constexpr uintptr_t SetupEnd = 0x42fdb73;
         inline constexpr uintptr_t SetupAlt = 0x42fb890;
         inline constexpr uintptr_t Draw = 0x42ff560;
    }

    namespace SpecialMesh {
         inline constexpr uintptr_t MeshId = 0xe0;
         inline constexpr uintptr_t Offset = 0xa0;
         inline constexpr uintptr_t Scale = 0xac;
         inline constexpr uintptr_t TextureId = 0x110;
    }

    namespace SunRaysEffect {
         inline constexpr uintptr_t Enabled = 0x98;
         inline constexpr uintptr_t Intensity = 0xa0;
         inline constexpr uintptr_t Spread = 0xa4;
    }

    namespace Team {
         inline constexpr uintptr_t TeamColor = 0xa0;
         inline constexpr uintptr_t BrickColor = 0xa0;
    }

    namespace Terrain {
         inline constexpr uintptr_t GrassLength = 0x218;
         inline constexpr uintptr_t WaterColor = 0x208;
         inline constexpr uintptr_t WaterReflectance = 0x220;
         inline constexpr uintptr_t WaterTransparency = 0x224;
         inline constexpr uintptr_t WaterWaveSize = 0x228;
         inline constexpr uintptr_t WaterWaveSpeed = 0x22c;
         inline constexpr uintptr_t MaterialColors = 0x4e8;
    }

    namespace TextButton {
         inline constexpr uintptr_t AutoButtonColor = 0x6ac;
         inline constexpr uintptr_t ContentText = 0xcb8;
         inline constexpr uintptr_t LineHeight = 0xd80;
         inline constexpr uintptr_t LocalizedText = 0xd18;
         inline constexpr uintptr_t MaxVisibleGraphemes = 0xd84;
         inline constexpr uintptr_t Modal = 0x6ad;
         inline constexpr uintptr_t RichText = 0xda5;
         inline constexpr uintptr_t Selected = 0x6ae;
         inline constexpr uintptr_t Text = 0xd38;
         inline constexpr uintptr_t TextDirection = 0xd88;
         inline constexpr uintptr_t TextScaled = 0xda7;
         inline constexpr uintptr_t TextSize = 0xd8c;
         inline constexpr uintptr_t TextStrokeColor3 = 0xd74;
         inline constexpr uintptr_t TextStrokeTransparency = 0xd90;
         inline constexpr uintptr_t TextTransparency = 0xd94;
         inline constexpr uintptr_t TextTruncate = 0xd98;
         inline constexpr uintptr_t TextWrapped = 0xda8;
         inline constexpr uintptr_t TextXAlignment = 0xd9c;
         inline constexpr uintptr_t TextYAlignment = 0xda0;
    }

    namespace TextLabel {
         inline constexpr uintptr_t ContentText = 0xa38;
         inline constexpr uintptr_t LineHeight = 0xb00;
         inline constexpr uintptr_t LocalizedText = 0xa98;
         inline constexpr uintptr_t MaxVisibleGraphemes = 0xb04;
         inline constexpr uintptr_t RichText = 0xb25;
         inline constexpr uintptr_t Text = 0xab8;
         inline constexpr uintptr_t TextColor3 = 0xae8;
         inline constexpr uintptr_t TextDirection = 0xb08;
         inline constexpr uintptr_t TextScaled = 0xb27;
         inline constexpr uintptr_t TextSize = 0xb0c;
         inline constexpr uintptr_t TextStrokeColor3 = 0xaf4;
         inline constexpr uintptr_t TextStrokeTransparency = 0xb10;
         inline constexpr uintptr_t TextTransparency = 0xb14;
         inline constexpr uintptr_t TextTruncate = 0xb18;
         inline constexpr uintptr_t TextWrapped = 0xb28;
         inline constexpr uintptr_t TextXAlignment = 0xb1c;
         inline constexpr uintptr_t TextYAlignment = 0xb20;
    }

    namespace Tool {
         inline constexpr uintptr_t CanBeDropped = 0x4b0;
         inline constexpr uintptr_t Enabled = 0x4b1;
         inline constexpr uintptr_t Grip = 0x480;
         inline constexpr uintptr_t GripForward = 0x488;
         inline constexpr uintptr_t GripPos = 0x4a4;
         inline constexpr uintptr_t GripRight = 0x480;
         inline constexpr uintptr_t GripUp = 0x484;
         inline constexpr uintptr_t ManualActivationOnly = 0x4b2;
         inline constexpr uintptr_t RequiresHandle = 0x4b3;
         inline constexpr uintptr_t Tooltip = 0x460;
    }

    namespace VehicleSeat {
         inline constexpr uintptr_t MaxSpeed = 0x208;
         inline constexpr uintptr_t Occupant = 0x1f0;
         inline constexpr uintptr_t SteerFloat = 0x20c;
         inline constexpr uintptr_t ThrottleFloat = 0x210;
         inline constexpr uintptr_t Torque = 0x214;
         inline constexpr uintptr_t TurnSpeed = 0x218;
    }

    namespace Weld {
         inline constexpr uintptr_t Part0 = 0x100;
         inline constexpr uintptr_t Part1 = 0x110;
    }

    namespace Value {
         inline constexpr uintptr_t Value = 0xa0;
    }

    namespace Misc {
         inline constexpr uintptr_t Value = 0xa0;
    }

    namespace GuiBase2D {
         inline constexpr uintptr_t AbsolutePosition = 0xf4;
         inline constexpr uintptr_t AbsoluteRotation = 0xd0;
         inline constexpr uintptr_t AbsoluteSize = 0xfc;
    }

    namespace SpawnLocation {
         inline constexpr uintptr_t ForcefieldDuration = 0x1d0;
    }

    namespace World {
         inline constexpr uintptr_t Gravity = 0x298;
         inline constexpr uintptr_t FallenPartsDestroyHeight = 0x28c;
         inline constexpr uintptr_t Primitives = 0x320;
    }

    namespace Primitive {
         inline constexpr uintptr_t Size = 0x1c4;
         inline constexpr uintptr_t Flags = 0x1be;
         inline constexpr uintptr_t PrimitiveFlags = 0x1be;
    }

    namespace PrimitiveFlags {
         inline constexpr uintptr_t Anchored = 0x1;
         inline constexpr uintptr_t CanCollide = 0x2;
         inline constexpr uintptr_t CanTouch = 0x4;
         inline constexpr uintptr_t CanQuery = 0x8;
    }

    namespace WorldRoot {
         inline constexpr uintptr_t VbPtr = 0xa0;
         inline constexpr uintptr_t RaycastBoundDesc = 0x8ad36b0;
         inline constexpr uintptr_t RaycastBoundFn = 0xb0;
    }

    namespace TechniqueArray {
         inline constexpr uintptr_t BeginOffset = 0x0;
         inline constexpr uintptr_t EndOffset = 0x8;
         inline constexpr uintptr_t EntryStride = 0x88;
    }

    namespace MaterialLayer {
         inline constexpr uintptr_t Stride = 0x88;
         inline constexpr uintptr_t FillModeByte = 0x11;
         inline constexpr uintptr_t MatFlags = 0x18;
         inline constexpr uintptr_t Param = 0x1c;
         inline constexpr uintptr_t Flags2 = 0x20;
         inline constexpr uintptr_t ColorData = 0x24;
    }

    namespace FastClusterEntity::Context {
         inline constexpr uintptr_t PrimitivePoolPtr = 0x198;
    }

    namespace FastClusterEntity::PrimitivePool {
         inline constexpr uintptr_t ArrayBase = 0x20;
    }

    namespace FastClusterEntity::PrimitiveRecord {
         inline constexpr uintptr_t Stride = 0x30;
    }

    namespace D3D11Device {
         inline constexpr uintptr_t CreateBuffer = 0x3;
         inline constexpr uintptr_t CreateTexture2D = 0x5;
         inline constexpr uintptr_t CreateShaderResourceView = 0x7;
         inline constexpr uintptr_t CreateRenderTargetView = 0x9;
         inline constexpr uintptr_t CreateVertexShader = 0xc;
         inline constexpr uintptr_t CreatePixelShader = 0xf;
         inline constexpr uintptr_t CreateBlendState = 0x14;
         inline constexpr uintptr_t CreateDepthStencilState = 0x15;
         inline constexpr uintptr_t CreateRasterizerState = 0x16;
         inline constexpr uintptr_t CreateSamplerState = 0x17;
    }

    namespace D3D11Context {
         inline constexpr uintptr_t PSSetShaderResources = 0x8;
         inline constexpr uintptr_t PSSetShader = 0x9;
         inline constexpr uintptr_t PSSetSamplers = 0xa;
         inline constexpr uintptr_t VSSetShader = 0xb;
         inline constexpr uintptr_t Draw = 0xd;
         inline constexpr uintptr_t PSSetConstantBuffers = 0x10;
         inline constexpr uintptr_t IASetInputLayout = 0x11;
         inline constexpr uintptr_t GSSetShader = 0x17;
         inline constexpr uintptr_t IASetPrimitiveTopology = 0x18;
         inline constexpr uintptr_t OMSetRenderTargets = 0x21;
         inline constexpr uintptr_t OMSetBlendState = 0x23;
         inline constexpr uintptr_t OMSetDepthStencilState = 0x24;
         inline constexpr uintptr_t RSSetState = 0x2b;
         inline constexpr uintptr_t RSSetViewports = 0x2c;
         inline constexpr uintptr_t UpdateSubresource = 0x30;
         inline constexpr uintptr_t ClearRenderTargetView = 0x32;
         inline constexpr uintptr_t PSGetShaderResources = 0x49;
         inline constexpr uintptr_t PSGetShader = 0x4a;
         inline constexpr uintptr_t PSGetSamplers = 0x4b;
         inline constexpr uintptr_t VSGetShader = 0x4c;
         inline constexpr uintptr_t PSGetConstantBuffers = 0x4d;
         inline constexpr uintptr_t IAGetInputLayout = 0x4e;
         inline constexpr uintptr_t IAGetPrimitiveTopology = 0x53;
         inline constexpr uintptr_t OMGetRenderTargets = 0x59;
         inline constexpr uintptr_t OMGetBlendState = 0x5b;
         inline constexpr uintptr_t OMGetDepthStencilState = 0x5c;
         inline constexpr uintptr_t RSGetState = 0x5e;
         inline constexpr uintptr_t RSGetViewports = 0x5f;
    }

    namespace DxgiSwapChain {
         inline constexpr uintptr_t Present = 0x8;
         inline constexpr uintptr_t GetBuffer = 0x9;
    }

    namespace NativeChams {
         inline constexpr uintptr_t DrawWrapperRet = 0x330152b;
         inline constexpr uintptr_t WrapperRetStep = 0x60;
         inline constexpr uintptr_t DescGeometry = 0x0;
         inline constexpr uintptr_t EntityDrawRet = 0x44e661b;
         inline constexpr uintptr_t ItemSlot = 0x0;
         inline constexpr uintptr_t ItemDesc = 0x10;
    }

    namespace Alloc {
         inline constexpr uintptr_t SharedAddRef = 0x77de70;
         inline constexpr uintptr_t SharedRelease = 0x752010;
         inline constexpr uintptr_t Malloc = 0x751fb0;
         inline constexpr uintptr_t DefaultArena = 0x93b2430;
    }

    namespace LightingParameters {
         inline constexpr uintptr_t TrueSunPosition = 0x168;
         inline constexpr uintptr_t TrueMoonPosition = 0x174;
         inline constexpr uintptr_t LightDirection = 0x158;
         inline constexpr uintptr_t Source = 0x164;
         inline constexpr uintptr_t LightColor = 0x14c;
         inline constexpr uintptr_t SkyAmbient = 0x140;
         inline constexpr uintptr_t GeographicLatitude = 0x120;
         inline constexpr uintptr_t SkyAmbient2 = 0x124;
    }

    namespace Variant {
         inline constexpr uintptr_t TypeBool = 0x9381d20;
         inline constexpr uintptr_t TypeDouble = 0x9381e60;
         inline constexpr uintptr_t TypeString = 0x9381eb0;
         inline constexpr uintptr_t TypeInstance = 0x9381be0;
         inline constexpr uintptr_t TypeVector3 = 0x9381f00;
         inline constexpr uintptr_t Storage = 0x10;
         inline constexpr uintptr_t Size = 0x50;
         inline constexpr uintptr_t MgrBool = 0x92b14b0;
         inline constexpr uintptr_t MgrDouble = 0x92b1858;
         inline constexpr uintptr_t MgrString = 0x92b12e0;
         inline constexpr uintptr_t MgrInstance = 0x92b16d0;
         inline constexpr uintptr_t MgrVector3 = 0x92b19f0;
         inline constexpr uintptr_t MgrFloat = 0x92b1298;
         inline constexpr uintptr_t MgrInt = 0x92b1308;
         inline constexpr uintptr_t MgrVector2 = 0x92b2ea0;
         inline constexpr uintptr_t MgrColor3 = 0x92b31e8;
         inline constexpr uintptr_t MgrCFrame = 0x92b16b8;
    }

    namespace TaskScheduler {
         inline constexpr uintptr_t Pointer = 0x939fa88;
         inline constexpr uintptr_t JobStart = 0xc8;
         inline constexpr uintptr_t JobEnd = 0xd0;
         inline constexpr uintptr_t JobName = 0x18;
         inline constexpr uintptr_t MaxFps = 0xb0;
         inline constexpr uintptr_t MaxFPS = 0xb0;
    }

    namespace RenderJob {
         inline constexpr uintptr_t FakeDataModel = 0x198;
         inline constexpr uintptr_t RenderView = 0x1e0;
         inline constexpr uintptr_t FrameDtAlt = 0xb8;
         inline constexpr uintptr_t FrameDt = 0xc0;
    }

    namespace TouchSend {
         inline constexpr uintptr_t Make = 0x4cc1590;
    }

    namespace ClassDescriptor {
         inline constexpr uintptr_t PropertyDescriptors = 0x40;
         inline constexpr uintptr_t EventDescriptors = 0x88;
         inline constexpr uintptr_t FunctionDescriptors = 0xd0;
         inline constexpr uintptr_t Creator = 0x240;
         inline constexpr uintptr_t ClassName = 0x8;
    }

    namespace Descriptor {
         inline constexpr uintptr_t Name = 0x8;
    }

    namespace PropertyDescriptor {
         inline constexpr uintptr_t TType = 0x70;
         inline constexpr uintptr_t GetSetImpl = 0xb8;
    }

    namespace FunctionDescriptor {
         inline constexpr uintptr_t Function = 0x80;
    }

    namespace Creator {
         inline constexpr uintptr_t MapStart = 0x8c10338;
         inline constexpr uintptr_t MapEnd = 0x8c10340;
    }

    namespace ICreator {
         inline constexpr uintptr_t Create = 0x0;
    }

    namespace Fire {
         inline constexpr uintptr_t FireProximityPrompt = 0x3b5d480;
    }

    namespace Functions {
         inline constexpr uintptr_t Print = 0x1da7d10;
         inline constexpr uintptr_t RaisePropertyChanged = 0xb1fb90;
         inline constexpr uintptr_t SetParentInternal = 0x1df9c30;
         inline constexpr uintptr_t SetParent = 0xa7ac50;
    }

    namespace MeshContentProvider {
         inline constexpr uintptr_t LruHolder = 0xc0;
    }

    namespace LruHolder {
         inline constexpr uintptr_t MemEnforcedLRUCache = 0x20;
    }

    namespace MemEnforcedLRUCache {
         inline constexpr uintptr_t Head = 0x8;
    }

    namespace LruNode {
         inline constexpr uintptr_t Next = 0x0;
         inline constexpr uintptr_t MeshId = 0x10;
         inline constexpr uintptr_t CachedItem = 0x40;
    }

    namespace CachedItem {
         inline constexpr uintptr_t FileMeshData = 0x40;
    }

    namespace FileMeshData {
         inline constexpr uintptr_t AabbMin = 0x180;
         inline constexpr uintptr_t AabbMax = 0x18c;
         inline constexpr uintptr_t Vertices = 0x0;
         inline constexpr uintptr_t VerticesEnd = 0x8;
         inline constexpr uintptr_t Faces = 0x30;
         inline constexpr uintptr_t FacesEnd = 0x38;
    }

    namespace ModuleScript {
         inline constexpr uintptr_t IsRobloxScript = 0x130;
    }

    namespace InputObject {
         inline constexpr uintptr_t MousePosition = 0xd4;
    }

    namespace MaterialColors {
         inline constexpr uintptr_t Asphalt = 0x30;
         inline constexpr uintptr_t Basalt = 0x27;
         inline constexpr uintptr_t Brick = 0xf;
         inline constexpr uintptr_t Cobblestone = 0x33;
         inline constexpr uintptr_t Concrete = 0xc;
         inline constexpr uintptr_t CrackedLava = 0x2d;
         inline constexpr uintptr_t Glacier = 0x1b;
         inline constexpr uintptr_t Grass = 0x6;
         inline constexpr uintptr_t Ground = 0x2a;
         inline constexpr uintptr_t Ice = 0x36;
         inline constexpr uintptr_t LeafyGrass = 0x39;
         inline constexpr uintptr_t Limestone = 0x3f;
         inline constexpr uintptr_t Mud = 0x24;
         inline constexpr uintptr_t Pavement = 0x42;
         inline constexpr uintptr_t Rock = 0x18;
         inline constexpr uintptr_t Salt = 0x3c;
         inline constexpr uintptr_t Sand = 0x12;
         inline constexpr uintptr_t Sandstone = 0x21;
         inline constexpr uintptr_t Slate = 0x9;
         inline constexpr uintptr_t Snow = 0x1e;
         inline constexpr uintptr_t WoodPlanks = 0x15;
    }

}
