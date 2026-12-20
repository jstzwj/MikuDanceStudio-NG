// CC0-1.0. Scalar FX9 targets, compile arguments and intermediate readback.
float Script : STANDARDSGLOBAL <
    string ScriptClass="scene"; string ScriptOrder="postprocess"; string ScriptOutput="color";
> = .8;
texture Visibility : RENDERCOLORTARGET < string Format="A8"; >;
texture Shadow : RENDERCOLORTARGET < string Format="L8"; >;
texture Cascade : RENDERCOLORTARGET < string Format="R32F"; int2 Dimensions={32,24}; >;
texture SceneColor : RENDERCOLORTARGET < string Format="A8R8G8B8"; >;
texture SceneDepth : RENDERDEPTHSTENCILTARGET < string Format="D24S8"; >;
float2 ViewSize : VIEWPORTPIXELSIZE;
// The FX9 preshader cancels the two products along the perpendicular axis.
// Use the current viewport so the test also exercises a resized device.
float3 BasisDirection = {-.40824825, -.8164965, .40824825};
float3 ProjectBasis(float3 v, float distance) {
    float3 axis = cross(float3(0,0,1),v);
    if (any(axis)) axis = normalize(axis);
    float3x3 basis = {axis.x, 0, 0, axis.y, 0, 0, axis.z, 0, 1};
    return float3(mul(-v * distance, basis).x, axis.xy);
}
static float3 translated = ProjectBasis(BasisDirection, ViewSize.x+937.25);
float4 ReceiverColumn = {.89442718029,-.44721359015,0,-4.4721355438};
static float4x4 ReceiverProjection = {
    ReceiverColumn.x,0,0,0, ReceiverColumn.y,1,0,0, ReceiverColumn.z,0,1,0, ReceiverColumn.w,0,0,1
};
float ProjectPoint(float3 receiver) {
    return mul(float4(receiver,1),ReceiverProjection).x;
}
float4 ClearColor = 0;
float ClearDepth = 1;

#define POINT_SAMPLER(name, image) sampler name = sampler_state { Texture=<image>; \
    MinFilter=POINT; MagFilter=POINT; MipFilter=NONE; AddressU=CLAMP; AddressV=CLAMP; };
POINT_SAMPLER(VisibilitySampler, Visibility)
POINT_SAMPLER(ShadowSampler, Shadow)
POINT_SAMPLER(CascadeSampler, Cascade)
sampler VisibilityBorder = sampler_state { Texture=<Visibility>;
    MinFilter=NONE; MagFilter=NONE; MipFilter=NONE; AddressU=BORDER; AddressV=BORDER;
    BorderColor=0.0;
};

struct Vertex { float4 position:POSITION; float2 uv:TEXCOORD0; };
Vertex Fullscreen(float3 p:POSITION,float4 uv:TEXCOORD) {
    Vertex v; v.position=float4(p,1); v.uv=uv.xy+.5/ViewSize; return v;
}
float4 WriteColor(uniform float4 color):COLOR { return color; }
float4 Tap(sampler image,float2 uv) { return tex2Dlod(image,float4(uv,0,0)); }
float4 UpdateVisibility(float4 uv:TEXCOORD0):COLOR {
    return float4(0,0,0,Tap(VisibilitySampler,uv.xy).a+63.f/255.f);
}
float4 ReadChannels(float2 uv:TEXCOORD0,float4 screen:SV_Position,
                    uniform sampler visibility,uniform float2 offset):COLOR {
    float4 a=Tap(visibility,uv+offset);
    float4 l=Tap(ShadowSampler,uv);
    float4 f=Tap(CascadeSampler,uv);
    bool valid=all(a.rgb==0)&&all(l.rgb==l.rrr)&&l.a==1&&all(f.gba==1)
        && abs(translated.x)<1e-8 && all(translated.yz==float2(.89442718029,-.44721359015))
        &&all(Tap(VisibilityBorder,float2(-1,-1))==0)&&all(frac(screen.xy)==0);
    // At column 1 the SM3 MAD/FRC/MAD sequence maps +/-2^20 to +/-3*pi/32.
    // A constant call is folded at its original angle by the FX compiler.
    float2 wave=sin(float2(screen.x,-screen.x)*1048576.0);
    valid=valid && (screen.x!=1 || all(abs(wave-float2(.290285,-.290285))<.001))
                && abs(sin(1048576.0)-.330493)<.001;
    // These exact binary32 inputs distinguish the two DP2 accumulation orders.
    float phase=sin(dot(screen.xy*float2(.5078123807907104,.5437498688697815),
                        float2(34.483,89.637)));
    float2 seed=screen.xy*float2(.5078123807907104,.5437498688697815);
    float angle=mad(seed.y,89.637,seed.x*34.483);
    float reduced=mad(frac(mad(angle,.159154937,.5)),6.28318548,-3.14159274);
    valid=valid && (any(screen.xy!=1) || abs(phase-sin(reduced))<.000002);
    // The SM3 DP4 rounds the projected coordinate before it seeds shadow filtering.
    float3 receiver=float3(screen.xy*float2(1.2227909564971924,3.362680196762085),44.28125);
    valid=valid && (any(screen.xy!=1) || ProjectPoint(receiver)==-4.882274627685547);
    // A one-ULP change in the DP3 sum can wrap the fractional shadow seed.
    // DX9 readback gives the same three R8 bytes for fused and split MAD
    // in X,Y,Z order. Accumulating Y first gives 247 instead of 0.
    float2 cell=screen.xy+float2(151,118);
    float2 p=frac(cell*float2(.01953125,.04296875))*128+float2(-64.340622,-72.465622);
    float seed3=frac(dot(p.xyx*p.xyy,float3(20.390625,60.703125,2.4281209)));
    if (screen.y==0 && screen.x<3) {
        float reference=screen.x==0 ? 0 : (screen.x==1 ? 183 : 96);
        valid=valid && abs(seed3*255-reference)<=.5;
    }
    float4 expected=float4(a.a,l.g,f.r,1);
    float4 checked=expected>=0 ? expected : 0;
    return valid ? checked : float4(1,0,1,0);
}

#define BUFFER_STATES CullMode=None; ZEnable=false; ZWriteEnable=false; \
    AlphaTestEnable=false; AlphaBlendEnable=false; \
    FillMode=Solid; DepthBias=0; SlopeScaleDepthBias=0; \
    SRGBWriteEnable=false; SeparateAlphaBlendEnable=false; BlendOp=Add; \
    VertexShader=compile vs_3_0 Fullscreen();

technique ScalarTargets < string Script=
    "ClearSetColor=ClearColor;ClearSetDepth=ClearDepth;RenderDepthStencilTarget=SceneDepth;"
    "ClearSetStencil=LegacyUnusedStencil;"
    "RenderColorTarget=SceneColor;Clear=Color;Clear=Depth;ScriptExternal=Color;"
    "RenderColorTarget=Visibility;Clear=Color;Pass=MarkStencil;Pass=VisibilityWrite;Pass=VisibilityUpdate;"
    "RenderDepthStencilTarget=;"
    "RenderColorTarget=Shadow;Pass=ShadowWrite;"
    "RenderColorTarget=Cascade;Clear=Color;Pass=CascadeWrite;"
    "RenderColorTarget=;Clear=Color;Pass=Compose;"; > {
    pass MarkStencil < string Script="Draw=Buffer;"; > {
        BUFFER_STATES
        ColorWriteEnable=false; StencilEnable=true; StencilFunc=ALWAYS;
        StencilRef=1; StencilPass=REPLACE; StencilWriteMask=1;
        PixelShader=compile ps_3_0 WriteColor(float4(1,1,1,1));
    }
    pass VisibilityWrite < string Script="Draw=Buffer;"; > {
        BUFFER_STATES
        StencilEnable=true; StencilFunc=EQUAL; StencilRef=1; StencilWriteMask=0;
        PixelShader=compile ps_3_0 WriteColor(float4(.25,.5,.75,64.f/255.f));
    }
    pass VisibilityUpdate < string Script="Draw=Buffer;"; > {
        BUFFER_STATES
        StencilEnable=true; StencilFunc=EQUAL; StencilRef=1; StencilWriteMask=0;
        PixelShader=compile ps_3_0 UpdateVisibility();
    }
    pass ShadowWrite < string Script="Draw=Buffer;"; > {
        BUFFER_STATES
        PixelShader=compile ps_3_0 WriteColor(float4(127.f/255.f,.25,.3,.8));
    }
    pass CascadeWrite < string Script="Draw=Buffer;"; > {
        BUFFER_STATES
        PixelShader=compile ps_3_0 WriteColor(float4(.25,.4,.55,.75));
    }
    pass Compose < string Script="Draw=Buffer;"; > {
        BUFFER_STATES
        PixelShader=compile ps_3_0 ReadChannels(VisibilitySampler,float2(1/ViewSize.x,0));
    }
}
