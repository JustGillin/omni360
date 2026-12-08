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

static bool g_avatarOn = false;
static IDirect3DDevice9 *g_device = NULL;
static LPXAVATARRENDERER g_renderer = NULL;
static int g_user = -2; // -2: never set
static IDirect3DSurface9 *g_target = NULL, *g_depth = NULL;
static IDirect3DTexture9 *g_texture = NULL;
static DWORD g_lastAt = 0;
static bool g_ready = false; // the renderer has drawn the avatar at least once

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
}

void AvatarStop()
{
    ReleaseRenderer();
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
    dprintf("[avatar] loading profile %d's avatar\n", user);
}

IDirect3DTexture9 *AvatarRender()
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

    XMMATRIX model, view, projection;
    g_renderer->GetMatrices(XAVATAR_RENDER_VIEW_FULL_BODY, (float)AVATAR_TEX_W / (float)AVATAR_TEX_H, &model, &view,
                            &projection);
    if (SUCCEEDED(g_renderer->Render(g_device, model, view, projection)))
    {
        g_device->Resolve(D3DRESOLVE_RENDERTARGET0, NULL, g_texture, NULL, 0, 0, NULL, 0.0f, 0, NULL);
        if (!g_ready)
            dprintf("[avatar] drawn\n");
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
