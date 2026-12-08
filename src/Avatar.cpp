/*
FILE : Avatar.cpp
PROJECT : Omni360
DESCRIPTION : The signed-in profile's avatar, drawn into a texture by the
              system's avatar renderer. See Avatar.h.

The renderer is the XDK's IXAvatarRenderer (xavatar2.lib), as the SDK's
AvatarRenderer sample uses it: XAvatarInitialize with the device, the
profile's metadata, XAvatarCreateRenderer, then each frame Update and Render
into a render target with a depth buffer. The UI keeps its back buffer at
the start of EDRAM and draws nothing in it until a frame begins, so the
avatar's target and depth go there too, before the frame, and are resolved
into a texture - as the spines' names are (BakeSpineLabels).
*/

#include "Avatar.h"
#include "OutputConsole.h"

#include <xavatar.h>
#include <xgraphics.h> // XGAddress2DTiledOffset: a resolve writes the GPU's tiled layout

static bool g_avatarOn = false;
static IDirect3DDevice9 *g_device = NULL;
static LPXAVATARRENDERER g_renderer = NULL;
static int g_user = -2; // -2: never set
static IDirect3DSurface9 *g_target = NULL, *g_depth = NULL;
static IDirect3DTexture9 *g_texture = NULL;
static DWORD g_lastAt = 0;
static bool g_ready = false; // the renderer has drawn the avatar at least once
// Where the whole avatar is in the texture, 0 to 1 (left, top, right,
// bottom): all of it until it's been fitted (FitToAvatar).
static float g_area[4] = {0.0f, 0.0f, 1.0f, 1.0f};
// Where its pixels have been seen in the texture since it loaded, all of it
// drawn (left, top, right, bottom, in texels; g_seen[0] < 0 none yet) -
// read back now and then (MeasureAvatar), as the box above is loose.
static int g_seen[4] = {-1, -1, -1, -1};
static DWORD g_fence = 0;         // the last resolve's, to read it only once it's done
static DWORD g_readyAt = 0;       // when it was first drawn
static unsigned g_frames = 0;
static bool g_lastFull = true;    // the framing last drawn
static LPXAVATARANIMATION g_wave = NULL; // the console's own wave, loaded once
static bool g_waveDue = false;           // to wave as soon as it can

bool AvatarStart(IDirect3DDevice9 *device)
{
    if (g_avatarOn)
        return true;
    if (device == NULL)
        return false;
    // Its assets load on hardware thread 5, beside a cover worker: mostly
    // waiting on the drive.
    const HRESULT hr = XAvatarInitialize(XAVATAR_COORDINATE_SYSTEM_RIGHT_HANDED, XAVATAR_INITIALIZE_FLAGS_ENABLERENDERER,
                                         5, 2, device);
    if (FAILED(hr))
    {
        dprintf("[avatar] XAvatarInitialize failed: %08lX\n", (unsigned long)hr);
        return false;
    }
    g_device = device;

    // Its colour and depth at the start of EDRAM, over the back buffer,
    // which isn't in use between frames.
    D3DSURFACE_PARAMETERS params = {0};
    if (FAILED(device->CreateRenderTarget(AVATAR_TEX_W, AVATAR_TEX_H, D3DFMT_A8R8G8B8, D3DMULTISAMPLE_NONE, 0, 0,
                                          &g_target, &params)))
    {
        dprintf("[avatar] couldn't make its render target\n");
        XAvatarShutdown();
        return false;
    }
    params.Base = g_target->Size / GPU_EDRAM_TILE_SIZE;
    params.HierarchicalZBase = 0;
    if (FAILED(device->CreateDepthStencilSurface(AVATAR_TEX_W, AVATAR_TEX_H, D3DFMT_D24S8, D3DMULTISAMPLE_NONE, 0, 0,
                                                 &g_depth, &params)) ||
        FAILED(device->CreateTexture(AVATAR_TEX_W, AVATAR_TEX_H, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &g_texture,
                                     NULL)))
    {
        dprintf("[avatar] couldn't make its depth buffer or texture\n");
        AvatarStop();
        XAvatarShutdown();
        return false;
    }
    // Optional: without it, the avatar just doesn't wave.
    if (FAILED(XAvatarLoadAnimation(&XAVATAR_ANIMATION_GENERIC_WAVE, 0, &g_wave)))
    {
        dprintf("[avatar] couldn't load the wave\n");
        g_wave = NULL;
    }
    g_avatarOn = true;
    dprintf("[avatar] started\n");
    return true;
}

static void ReleaseRenderer()
{
    if (g_renderer != NULL)
    {
        g_renderer->Release();
        g_renderer = NULL;
    }
    g_ready = false;
    g_seen[0] = -1;
    g_fence = 0;
}

void AvatarStop()
{
    ReleaseRenderer();
    if (g_wave != NULL)
        g_wave->Release();
    g_wave = NULL;
    if (g_texture != NULL)
        g_texture->Release();
    if (g_depth != NULL)
        g_depth->Release();
    if (g_target != NULL)
        g_target->Release();
    g_texture = NULL;
    g_depth = NULL;
    g_target = NULL;
    if (g_avatarOn)
        XAvatarShutdown();
    g_avatarOn = false;
}

void AvatarSetUser(int user)
{
    if (!g_avatarOn || user == g_user)
        return;
    g_user = user;
    ReleaseRenderer();
    if (user < 0)
        return;

    XAVATAR_METADATA metadata;
    const DWORD got = XAvatarGetMetadataLocalUser((DWORD)user, &metadata, NULL);
    if (got != ERROR_SUCCESS)
    {
        dprintf("[avatar] profile %d's avatar couldn't be read: %08lX\n", user, (unsigned long)got);
        return;
    }
    const HRESULT hr = XAvatarCreateRenderer(&metadata, XAVATAR_COMPONENT_MASK_ALL, XAVATAR_SHADOW_SIZE_NONE,
                                             XAVATAR_MIPMAP_RECOMMENDED_BUFFER_SIZE, 0, &g_renderer);
    if (FAILED(hr))
    {
        dprintf("[avatar] XAvatarCreateRenderer failed: %08lX\n", (unsigned long)hr);
        g_renderer = NULL;
        return;
    }
    g_lastAt = GetTickCount();
    g_waveDue = true; // hello, once it's here
    dprintf("[avatar] loading profile %d's avatar\n", user);
}

// The renderer's full-body framing leaves the avatar small in the middle of
// a lot of nothing. Closer in: the box it stays inside while idling, as its
// camera sees it, zoomed to fill the frame - keeping its shape - with a
// little room round it for a wave's hand.
#define AVATAR_FIT_ROOM 1.12f
static XMMATRIX FitToAvatar(const XMMATRIX &model, const XMMATRIX &view, const XMMATRIX &projection)
{
    XMVECTOR lo, hi;
    if (FAILED(g_renderer->GetDefaultBoundingBox(&lo, &hi)))
        return projection;
    const XMMATRIX all = XMMatrixMultiply(XMMatrixMultiply(model, view), projection);
    float x0 = 1.0e9f, y0 = 1.0e9f, x1 = -1.0e9f, y1 = -1.0e9f;
    for (int i = 0; i < 8; ++i)
    {
        const XMVECTOR corner = XMVectorSet(i & 1 ? XMVectorGetX(hi) : XMVectorGetX(lo),
                                            i & 2 ? XMVectorGetY(hi) : XMVectorGetY(lo),
                                            i & 4 ? XMVectorGetZ(hi) : XMVectorGetZ(lo), 1.0f);
        const XMVECTOR at = XMVector3TransformCoord(corner, all); // where it lands, -1 to 1 across and up
        const float x = XMVectorGetX(at), y = XMVectorGetY(at);
        x0 = x < x0 ? x : x0;
        x1 = x > x1 ? x : x1;
        y0 = y < y0 ? y : y0;
        y1 = y > y1 ? y : y1;
    }
    if (!(x1 > x0) || !(y1 > y0))
        return projection;
    float s = 2.0f / ((x1 - x0) * AVATAR_FIT_ROOM);
    const float sy = 2.0f / ((y1 - y0) * AVATAR_FIT_ROOM);
    s = sy < s ? sy : s;
    // After the projection, before the divide: scaled by s about the box's
    // middle, which goes to the frame's.
    const float cx = (x0 + x1) * 0.5f, cy = (y0 + y1) * 0.5f;
    const XMMATRIX zoom = XMMatrixSet(s, 0.0f, 0.0f, 0.0f,
                                      0.0f, s, 0.0f, 0.0f,
                                      0.0f, 0.0f, 1.0f, 0.0f,
                                      -s * cx, -s * cy, 0.0f, 1.0f);
    // The part of the texture the box, with its room, now covers: it fills
    // the frame one way, and is narrower (or shorter) the other.
    const float hx = (x1 - x0) * 0.5f * AVATAR_FIT_ROOM * s, hy = (y1 - y0) * 0.5f * AVATAR_FIT_ROOM * s;
    g_area[0] = 0.5f - hx * 0.5f;
    g_area[2] = 0.5f + hx * 0.5f;
    g_area[1] = 0.5f - hy * 0.5f;
    g_area[3] = 0.5f + hy * 0.5f;
    return XMMatrixMultiply(projection, zoom);
}

void AvatarArea(bool fullBody, float *u0, float *v0, float *u1, float *v1)
{
    if (!fullBody)
    {
        *u0 = 0.0f;
        *v0 = 0.0f;
        *u1 = 1.0f;
        *v1 = (float)AVATAR_TEX_W / (float)AVATAR_TEX_H; // its top square
        return;
    }
    if (g_seen[0] >= 0)
    {
        // Where it's been seen, and a little room round that.
        const float room = 10.0f;
        *u0 = ((float)g_seen[0] - room) / AVATAR_TEX_W;
        *v0 = ((float)g_seen[1] - room) / AVATAR_TEX_H;
        *u1 = ((float)g_seen[2] + 1.0f + room) / AVATAR_TEX_W;
        *v1 = ((float)g_seen[3] + 1.0f + room) / AVATAR_TEX_H;
        *u0 = *u0 < 0.0f ? 0.0f : *u0;
        *v0 = *v0 < 0.0f ? 0.0f : *v0;
        *u1 = *u1 > 1.0f ? 1.0f : *u1;
        *v1 = *v1 > 1.0f ? 1.0f : *v1;
        return;
    }
    *u0 = g_area[0];
    *v0 = g_area[1];
    *u1 = g_area[2];
    *v1 = g_area[3];
}

// Reads back the last frame's avatar, once the GPU's done with it, and
// widens g_seen to every texel it covers. A resolve always writes the GPU's
// tiled layout (a linear texture shows it scrambled), so each texel's found
// through XGAddress2DTiledOffset. Every second texel each way:
// enough for an edge, a quarter of the reads. Often while it's new - its
// idles and wave show their reach in the first seconds - then now and then.
static void MeasureAvatar()
{
    ++g_frames;
    const bool young = GetTickCount() - g_readyAt < 8000;
    if (g_fence == 0 || g_frames % (young ? 6 : 90) != 0 || g_device->IsFencePending(g_fence))
        return;
    D3DLOCKED_RECT lr;
    if (FAILED(g_texture->LockRect(0, &lr, NULL, D3DLOCK_READONLY)))
        return;
    int x0 = AVATAR_TEX_W, y0 = AVATAR_TEX_H, x1 = -1, y1 = -1;
    const DWORD *texels = (const DWORD *)lr.pBits;
    for (int y = 0; y < AVATAR_TEX_H; y += 2)
    {
        for (int x = 0; x < AVATAR_TEX_W; x += 2)
            if ((texels[XGAddress2DTiledOffset(x, y, AVATAR_TEX_W, 4)] >> 24) > 16)
            {
                x0 = x < x0 ? x : x0;
                x1 = x > x1 ? x : x1;
                y0 = y < y0 ? y : y0;
                y1 = y > y1 ? y : y1;
            }
    }
    g_texture->UnlockRect(0);
    if (x1 < 0)
        return;
    if (g_seen[0] < 0)
    {
        g_seen[0] = x0;
        g_seen[1] = y0;
        g_seen[2] = x1 + 1;
        g_seen[3] = y1 + 1;
        dprintf("[avatar] seen at %d,%d to %d,%d\n", x0, y0, x1 + 1, y1 + 1);
        return;
    }
    g_seen[0] = x0 < g_seen[0] ? x0 : g_seen[0];
    g_seen[1] = y0 < g_seen[1] ? y0 : g_seen[1];
    g_seen[2] = x1 + 1 > g_seen[2] ? x1 + 1 : g_seen[2];
    g_seen[3] = y1 + 1 > g_seen[3] ? y1 + 1 : g_seen[3];
}

void AvatarWave()
{
    g_waveDue = true;
}

IDirect3DTexture9 *AvatarRender(bool fullBody)
{
    if (!g_avatarOn || g_renderer == NULL)
        return NULL;

    const DWORD now = GetTickCount();
    float dt = (float)(now - g_lastAt) / 1000.0f;
    g_lastAt = now;
    if (dt > 0.25f)
        dt = 0.25f; // after a while off Home: on from where it was, not a jump
    if (FAILED(g_renderer->Update(dt)))
        return g_ready ? g_texture : NULL;
    const HRESULT status = g_renderer->GetStatus();
    if (status != S_OK)
        return g_ready ? g_texture : NULL; // still loading

    // Where the last frame's avatar was, before this frame draws over it -
    // for all of it only: head and shoulders keeps its square.
    if (fullBody != g_lastFull)
    {
        g_lastFull = fullBody;
        g_seen[0] = -1;
        g_readyAt = GetTickCount(); // a new framing: measure it often again
    }
    else if (fullBody && g_ready)
        MeasureAvatar();

    // A wave asked for: the console's wave, then its own idles again (a
    // NULL in the list is "an idle of its choosing").
    if (g_waveDue && (g_wave == NULL || g_wave->GetStatus() == S_OK))
    {
        g_waveDue = false;
        if (g_wave != NULL)
        {
            LPXAVATARANIMATION list[2] = {g_wave, NULL};
            const HRESULT played = g_renderer->PlayAnimations(2, list, XAVATAR_PLAYANIMATIONS_FLAGS_DEFAULT);
            if (FAILED(played))
                dprintf("[avatar] couldn't wave: %08lX\n", (unsigned long)played);
        }
    }

    IDirect3DSurface9 *oldTarget = NULL, *oldDepth = NULL;
    g_device->GetRenderTarget(0, &oldTarget);
    g_device->GetDepthStencilSurface(&oldDepth);
    D3DVIEWPORT9 oldViewport;
    g_device->GetViewport(&oldViewport);

    g_device->SetRenderTarget(0, g_target);
    g_device->SetDepthStencilSurface(g_depth);
    D3DVIEWPORT9 vp = {0, 0, AVATAR_TEX_W, AVATAR_TEX_H, 0.0f, 1.0f};
    g_device->SetViewport(&vp);
    g_device->SetRenderState(D3DRS_VIEWPORTENABLE, TRUE);
    g_device->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
    g_device->SetRenderState(D3DRS_ZENABLE, TRUE);
    g_device->SetRenderState(D3DRS_ZWRITEENABLE, TRUE);
    g_device->SetRenderState(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
    g_device->SetRenderState(D3DRS_STENCILENABLE, FALSE);
    g_device->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
    g_device->SetRenderState(D3DRS_COLORWRITEENABLE, D3DCOLORWRITEENABLE_ALL);
    // See-through round it, so it stands on whatever's behind.
    g_device->Clear(0, NULL, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL, 0x00000000, 1.0f, 0);

    // All of it in the whole texture, or head and shoulders in its top
    // square.
    if (!fullBody)
    {
        vp.Height = AVATAR_TEX_W;
        g_device->SetViewport(&vp);
    }
    XMMATRIX model, view, projection;
    g_renderer->GetMatrices(fullBody ? XAVATAR_RENDER_VIEW_FULL_BODY : XAVATAR_RENDER_VIEW_HEAD_AND_SHOULDERS,
                            (float)vp.Width / (float)vp.Height, &model, &view, &projection);
    if (fullBody)
        projection = FitToAvatar(model, view, projection);
    if (SUCCEEDED(g_renderer->Render(g_device, model, view, projection)))
    {
        g_device->Resolve(D3DRESOLVE_RENDERTARGET0, NULL, g_texture, NULL, 0, 0, NULL, 0.0f, 0, NULL);
        g_fence = g_device->InsertFence();
        if (!g_ready)
        {
            dprintf("[avatar] drawn\n");
            g_readyAt = GetTickCount();
        }
        g_ready = true;
    }

    g_device->SetRenderTarget(0, oldTarget);
    g_device->SetDepthStencilSurface(oldDepth);
    g_device->SetViewport(&oldViewport);
    g_device->SetRenderState(D3DRS_ZENABLE, FALSE);
    if (oldTarget != NULL)
        oldTarget->Release();
    if (oldDepth != NULL)
        oldDepth->Release();
    return g_ready ? g_texture : NULL;
}
