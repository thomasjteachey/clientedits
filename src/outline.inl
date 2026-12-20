// outline.inl - outline of the target and the mouseover unit (the WoW Forever
// client's "Outline mode"), part of postfx.cpp's translation unit (it shares
// the pass's device objects, DrawFull and Reset). [PostFX] Outline.
//
// HOW
//   1. Every M2 batch of the scene is drawn by one call (0x823A83 -> 0x8203B0,
//      the scene's draw state in ecx, the model at state+0x60; 0x829F13 is the
//      sun-shadow casters only). When the model belongs to the target or the
//      mouseover unit (the root of its attach chain, model+0x48, is the unit
//      model's root, so gear and mounts count),
//      IDirect3DDevice9::DrawIndexedPrimitive is swapped for OutlineDraw for
//      the length of that call, then put back.
//   2. OutlineDraw draws the game's triangles, then draws them once more into a
//      mask (red: target, green: mouseover; 0 = covered), with the game's own
//      shaders, against the game's depth (no writes): only what can be seen is
//      marked, so nothing is outlined through walls. Blended batches (glows,
//      stealth) are left out.
//   3. At the world's end PS_Outline draws a line around the covered pixels,
//      in the colour of the player's reaction to that unit (CGUnit_C::
//      GetReaction, the test the client's own colours use: hostile red,
//      unfriendly orange, neutral yellow, friendly green). The mouseover's
//      line is a little thinner and softer, the target's full width and strength.
//   See docs/OUTLINE_RE.md.

static const DWORD kSiteBatch      = 0x00823A83;   // call 0x8203B0: the scene's "Batch" element (type 0)
static const DWORD kBatchDraw      = 0x008203B0;   // thiscall(draw state), plain ret
static const BYTE  kBatchDrawSig[] = { 0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x10, 0x56, 0x8B, 0xF1 };
static const int   kStateModel     = 0x60;         // draw state -> the CM2Model being drawn
static const DWORD kObjectPtr      = 0x004D4DB0;   // cdecl(lo, hi, typeMask, file, line)
static const BYTE  kObjectPtrSig[] = { 0x55, 0x8B, 0xEC };
static const DWORD kTargetGuidAt   = 0x00BD07B0;
static const DWORD kMouseGuidAt    = 0x00BD07A0;
static const int   kUnitModel      = 0xB4;         // unit -> its CM2Model
static const int   kModelParent    = 0x48;         // CM2Model -> the model it is attached to
static const int   kVtDrawIdx      = 82;
static const DWORD kGetReaction    = 0x007251C0;   // thiscall(unit, other) -> 0 hated .. 7 exalted
static const BYTE  kGetReactionSig[] = { 0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x10, 0x53, 0x57 };
static const DWORD kGetActiveGuid  = 0x004D3790;   // cdecl () -> the active player's guid (edx:eax)
static const BYTE  kGetActiveSig[] = { 0x64, 0x8B, 0x0D, 0x2C, 0x00, 0x00, 0x00, 0xA1 };

typedef void    (__fastcall* BatchDraw_t)(void* state, void* edx);
typedef void*   (__cdecl*    ObjectPtr_t)(DWORD lo, DWORD hi, DWORD mask, const char* file, int line);
typedef int     (__thiscall* GetReaction_t)(void* unit, void* other);
typedef unsigned __int64 (__cdecl* GetActiveGuid_t)();
typedef HRESULT (__stdcall*  DrawIdx_t)(IDirect3DDevice9*, D3DPRIMITIVETYPE, INT, UINT, UINT, UINT, UINT);

static IDirect3DTexture9*      g_mask = NULL;
static IDirect3DSurface9*      g_maskSurf = NULL;
static IDirect3DPixelShader9*  g_psOutline = NULL;
static UINT                    g_maskW = 0, g_maskH = 0;
static bool                    g_maskUsed = false;      // something drawn into it this frame
static bool                    g_rootsKnown = false;    // looked up this frame
static void*                   g_root[2] = { NULL, NULL };   // target, mouseover
static int                     g_curClass = -1;
static DrawIdx_t               g_nextDrawIdx = NULL;
static bool                    g_outlineBroken = false;
static bool                    g_saidOutline = false;
static bool                    g_reactOk = false;       // GetReaction and the active guid found
// the line of each (rgb, strength), PS_Outline's c1 (target) and c2 (mouseover);
// yellow until the reaction is known
static const float             kStrength[2] = { 1.0f, 0.75f };
static const float             kHoverWidth = 0.75f;     // of the target line's
static float                   g_look[2][4] = { { 1.0f, 0.85f, 0.1f, 1.0f }, { 1.0f, 0.85f, 0.1f, 0.75f } };

static void* ModelRoot(void* m)
{
    for (int i = 0; m && i < 8; ++i) {
        void* parent = *(void**)((BYTE*)m + kModelParent);
        if (!parent) break;
        m = parent;
    }
    return m;
}

static BYTE* UnitAt(DWORD lo, DWORD hi)
{
    if (!lo && !hi) return NULL;
    return (BYTE*)((ObjectPtr_t)kObjectPtr)(lo, hi, 8, __FILE__, __LINE__);
}

static void* UnitRoot(DWORD guidAt, BYTE** unitOut)
{
    BYTE* unit = UnitAt(((const DWORD*)guidAt)[0], ((const DWORD*)guidAt)[1]);
    *unitOut = unit;
    return unit ? ModelRoot(*(void**)(unit + kUnitModel)) : NULL;
}

// The client's reaction colours, a little brighter for a thin line.
static void ReactionColour(int reaction, float* rgb)
{
    static const float kCol[4][3] = {
        { 1.00f, 0.18f, 0.12f },   // hated, hostile
        { 1.00f, 0.50f, 0.08f },   // unfriendly
        { 1.00f, 0.85f, 0.10f },   // neutral
        { 0.25f, 1.00f, 0.30f },   // friendly and up
    };
    int k = reaction <= 1 ? 0 : reaction == 2 ? 1 : reaction == 3 ? 2 : 3;
    rgb[0] = kCol[k][0]; rgb[1] = kCol[k][1]; rgb[2] = kCol[k][2];
}

// Each unit's line: its reaction colour, the target's strong, the mouseover's faint.
static void OutlineLooks(BYTE* const units[2])
{
    BYTE* me = NULL;
    if (g_reactOk) {
        unsigned __int64 g = ((GetActiveGuid_t)kGetActiveGuid)();
        me = UnitAt((DWORD)g, (DWORD)(g >> 32));
    }
    for (int i = 0; i < 2; ++i) {
        ReactionColour(me && units[i] ? ((GetReaction_t)kGetReaction)(me, units[i]) : 3, g_look[i]);
        g_look[i][3] = kStrength[i];
    }
}

// Frame done (world end): the mask is spent and the units are looked up again.
static void OutlineEndFrame()
{
    g_maskUsed = false;
    g_rootsKnown = false;
}

static bool OutlineEnsureMask(IDirect3DDevice9* dev, const D3DSURFACE_DESC& bb)
{
    if (g_mask && g_maskW == bb.Width && g_maskH == bb.Height) return true;
    RELEASE(g_maskSurf); RELEASE(g_mask);
    g_maskUsed = false;
    if (!MakeTarget(dev, bb.Width, bb.Height, D3DFMT_A8R8G8B8, &g_mask, &g_maskSurf)) {
        Log("outline: creating the %ux%u mask failed: outline off", bb.Width, bb.Height);
        g_outlineBroken = true;
        return false;
    }
    g_maskW = bb.Width; g_maskH = bb.Height;
    return true;
}

static void OutlineMaskDraw(IDirect3DDevice9* dev, D3DPRIMITIVETYPE p, INT base, UINT minIndex, UINT numVerts,
                            UINT start, UINT count)
{
    DWORD blend = 0;
    dev->GetRenderState(D3DRS_ALPHABLENDENABLE, &blend);
    if (blend) return;                 // glows, particles on the model, a stealthed unit
    IDirect3DSurface9* rt = NULL;
    if (FAILED(dev->GetRenderTarget(0, &rt)) || !rt) return;
    D3DSURFACE_DESC d = {};
    // the world's target only (the back buffer, or render scale's stand-in): not the shadow maps,
    // portraits or reflections
    if (RenderScale_IsWorldTarget(dev, rt) &&
        SUCCEEDED(rt->GetDesc(&d)) && d.MultiSampleType == D3DMULTISAMPLE_NONE && OutlineEnsureMask(dev, d)) {
        static const D3DRENDERSTATETYPE kRs[] = {
            D3DRS_COLORWRITEENABLE, D3DRS_ALPHABLENDENABLE, D3DRS_SRCBLEND, D3DRS_DESTBLEND, D3DRS_BLENDOP,
            D3DRS_SEPARATEALPHABLENDENABLE, D3DRS_ZWRITEENABLE, D3DRS_ZFUNC, D3DRS_STENCILENABLE,
            D3DRS_SRGBWRITEENABLE,
        };
        const int n = sizeof(kRs) / sizeof(kRs[0]);
        DWORD saved[n];
        for (int i = 0; i < n; ++i) dev->GetRenderState(kRs[i], &saved[i]);
        D3DVIEWPORT9 vp;
        dev->GetViewport(&vp);
        dev->SetRenderTarget(0, g_maskSurf);
        if (!g_maskUsed) {
            D3DVIEWPORT9 all = { 0, 0, g_maskW, g_maskH, 0.0f, 1.0f };
            dev->SetViewport(&all);
            dev->Clear(0, NULL, D3DCLEAR_TARGET, 0xFFFFFFFF, 1.0f, 0);
            g_maskUsed = true;
        }
        dev->SetViewport(&vp);
        dev->SetRenderState(D3DRS_COLORWRITEENABLE, g_curClass == 0 ? D3DCOLORWRITEENABLE_RED
                                                                   : D3DCOLORWRITEENABLE_GREEN);
        dev->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
        dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_ZERO);
        dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_ZERO);
        dev->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
        dev->SetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, FALSE);
        dev->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
        dev->SetRenderState(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
        dev->SetRenderState(D3DRS_STENCILENABLE, FALSE);
        dev->SetRenderState(D3DRS_SRGBWRITEENABLE, FALSE);
        g_nextDrawIdx(dev, p, base, minIndex, numVerts, start, count);
        dev->SetRenderTarget(0, rt);
        dev->SetViewport(&vp);
        for (int i = 0; i < n; ++i) dev->SetRenderState(kRs[i], saved[i]);
    }
    rt->Release();
}

static HRESULT __stdcall OutlineDraw(IDirect3DDevice9* dev, D3DPRIMITIVETYPE p, INT base, UINT minIndex,
                                     UINT numVerts, UINT start, UINT count)
{
    HRESULT hr = g_nextDrawIdx(dev, p, base, minIndex, numVerts, start, count);
    if (g_curClass >= 0)
        OutlineMaskDraw(dev, p, base, minIndex, numVerts, start, count);
    return hr;
}

// Which unit (if any) this batch's model belongs to.
static int OutlineClass(void* model)
{
    // its own box only: not under the centurionGraphics master switch (owner, 2026-12-20)
    if (!g_outline || g_failed || g_outlineBroken || !model) return -1;
    if (!g_rootsKnown) {
        BYTE* units[2];
        g_root[0] = UnitRoot(kTargetGuidAt, &units[0]);
        g_root[1] = UnitRoot(kMouseGuidAt, &units[1]);
        g_rootsKnown = true;
        if (g_root[0] || g_root[1]) OutlineLooks(units);
    }
    if (!g_root[0] && !g_root[1]) return -1;
    void* r = ModelRoot(model);
    return r == g_root[0] ? 0 : r == g_root[1] ? 1 : -1;
}

static bool SetSlot(void** slot, void* to)
{
    DWORD old = 0;
    if (!VirtualProtect(slot, sizeof(void*), PAGE_EXECUTE_READWRITE, &old)) return false;
    *slot = to;
    VirtualProtect(slot, sizeof(void*), old, &old);
    return true;
}

static void __fastcall BatchHook(void* state, void* edx)
{
    int cls = -1;
    void** slot = NULL;
    __try {
        void* model = state ? *(void**)((BYTE*)state + kStateModel) : NULL;
        // not inside the game's shadow scene: the mask draw would save and put back
        // the shadow map's states (colour writes off, the cascade's viewport), and
        // the scene's hold hands those to the game as its own: a black screen
        cls = Lighting_InShadowScene() ? -1 : OutlineClass(model);
        BYTE* gx = cls >= 0 ? *(BYTE**)kGxDevicePtr : NULL;
        IDirect3DDevice9* dev = gx ? *(IDirect3DDevice9**)(gx + kGx_D3DDevice) : NULL;
        if (dev && dev == g_dev) {
            // the slot holds whatever hooks are there now (lighting.cpp's);
            // ours sits in front for this one call only
            slot = &(*(void***)dev)[kVtDrawIdx];
            g_nextDrawIdx = (DrawIdx_t)*slot;
            g_curClass = cls;
            if (!SetSlot(slot, (void*)&OutlineDraw)) slot = NULL;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        g_outlineBroken = true;
        Log("outline: fault looking up the model (0x%08lX): outline off", GetExceptionCode());
    }
    ((BatchDraw_t)kBatchDraw)(state, edx);
    if (slot) SetSlot(slot, (void*)g_nextDrawIdx);
    g_curClass = -1;
}

// The line around the covered pixels, blended onto the finished world.
static void OutlineComposite(IDirect3DDevice9* dev)
{
    if (!g_maskUsed || !g_mask) return;
    IDirect3DSurface9* rt = NULL;
    if (FAILED(dev->GetRenderTarget(0, &rt)) || !rt) return;
    D3DSURFACE_DESC d = {};
    rt->GetDesc(&d);
    // (under render scale the mask is smaller than the back buffer: sampled by uv)
    if (!g_vs || !g_decl || !g_state ||
        (!g_psOutline && FAILED(dev->CreatePixelShader((const DWORD*)kPostFxOutlinePS, &g_psOutline)))) {
        rt->Release();
        return;
    }
    g_state->Capture();
    dev->SetRenderState(D3DRS_ZENABLE, D3DZB_FALSE);
    dev->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
    dev->SetRenderState(D3DRS_STENCILENABLE, FALSE);
    dev->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
    dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    dev->SetRenderState(D3DRS_FILLMODE, D3DFILL_SOLID);
    dev->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
    dev->SetRenderState(D3DRS_CLIPPLANEENABLE, 0);
    dev->SetRenderState(D3DRS_FOGENABLE, FALSE);
    dev->SetRenderState(D3DRS_SRGBWRITEENABLE, FALSE);
    dev->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
    dev->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
    dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
    dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
    dev->SetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, FALSE);
    dev->SetRenderState(D3DRS_COLORWRITEENABLE, D3DCOLORWRITEENABLE_RED | D3DCOLORWRITEENABLE_GREEN |
                                                D3DCOLORWRITEENABLE_BLUE);
    dev->SetVertexDeclaration(g_decl);
    dev->SetVertexShader(g_vs);
    dev->SetPixelShader(g_psOutline);
    float radius = d.Height / 540.0f;              // 2 px at 1080p
    if (radius < 1.0f) radius = 1.0f;
    const float c[4] = { radius / d.Width, radius / d.Height, radius * kHoverWidth / d.Width,
                         radius * kHoverWidth / d.Height };
    dev->SetPixelShaderConstantF(0, c, 1);
    dev->SetPixelShaderConstantF(1, &g_look[0][0], 2);
    Sampler(dev, 0, g_mask, true);
    DrawFull(dev, rt, d.Width, d.Height);
    dev->SetTexture(0, NULL);
    dev->SetRenderTarget(0, rt);
    rt->Release();
    g_state->Apply();
    // as after the main pass: tell the device hooks what the shaders are now
    IDirect3DVertexShader9* vs = NULL;
    if (SUCCEEDED(dev->GetVertexShader(&vs))) { dev->SetVertexShader(vs); if (vs) vs->Release(); }
    IDirect3DPixelShader9* ps = NULL;
    if (SUCCEEDED(dev->GetPixelShader(&ps))) { dev->SetPixelShader(ps); if (ps) ps->Release(); }
    if (!g_saidOutline) {
        g_saidOutline = true;
        Log("outline: first line drawn (%ux%u)", d.Width, d.Height);
    }
}

static void OutlineInstall()
{
    if (!Sig(kBatchDraw, kBatchDrawSig, sizeof(kBatchDrawSig), "M2 scene batch draw 0x8203B0") ||
        !Sig(kObjectPtr, kObjectPtrSig, sizeof(kObjectPtrSig), "ObjectPtr"))
        return;
    // without them every line stays yellow
    g_reactOk = Sig(kGetReaction, kGetReactionSig, sizeof(kGetReactionSig), "GetReaction") &&
                Sig(kGetActiveGuid, kGetActiveSig, sizeof(kGetActiveSig), "active player guid");
    if (!CallTargets(kSiteBatch, kBatchDraw)) {
        Log("outline: 0x%08X is not `call 0x%08X`: off", kSiteBatch, kBatchDraw);
        return;
    }
    if (WriteCall(kSiteBatch, (void*)&BatchHook))
        Log("outline: installed at 0x%08X", kSiteBatch);
}
