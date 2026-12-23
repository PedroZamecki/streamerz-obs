// SPDX-License-Identifier: GPL-2.0-or-later
// Shares textures as DMA-BUFs. OBS draws with OpenGL through EGL on Linux, and Mesa and NVIDIA can both name
// a texture's memory for another program (EGL_MESA_image_dma_buf_export). On other systems this says no, and
// the picture goes through shared memory.
#include "share.h"
#ifdef __linux__
#include <cstring>
#include <dlfcn.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

namespace {
// The few names used of EGL, so building needs no headers of it. OBS has the library loaded already.
using Pointer = void *;
constexpr int NOTHING = 0x3038; // EGL_NONE
constexpr unsigned TEXTURE_2D = 0x30B1; // EGL_GL_TEXTURE_2D
struct Egl {
    Pointer (*display)() = nullptr;
    Pointer (*context)() = nullptr;
    Pointer (*create)(Pointer, Pointer, unsigned, Pointer, const intptr_t *) = nullptr;
    unsigned (*destroy)(Pointer, Pointer) = nullptr;
    unsigned (*query)(Pointer, Pointer, int *, int *, uint64_t *) = nullptr;
    unsigned (*get)(Pointer, Pointer, int *, int32_t *, int32_t *) = nullptr;

    bool load()
    {
        void *library = dlopen("libEGL.so.1", RTLD_LAZY | RTLD_NOLOAD);
        if (!library)
            return false;
        const auto find = reinterpret_cast<Pointer (*)(const char *)>(dlsym(library, "eglGetProcAddress"));
        const auto one = [&](auto &function, const char *name) {
            Pointer at = dlsym(library, name);
            if (!at && find)
                at = find(name);
            function = reinterpret_cast<std::remove_reference_t<decltype(function)>>(at);
            return at != nullptr;
        };
        const bool all = one(display, "eglGetCurrentDisplay") && one(context, "eglGetCurrentContext") &&
                         one(create, "eglCreateImage") && one(destroy, "eglDestroyImage") &&
                         one(query, "eglExportDMABUFImageQueryMESA") && one(get, "eglExportDMABUFImageMESA");
        // OBS keeps it loaded.
        dlclose(library);
        return all;
    }
};

void close_files(streamerz::Textures &textures)
{
    for (auto &plane : textures.planes) {
        if (plane.file >= 0)
            close(plane.file);
        plane.file = -1;
    }
}

bool name_texture(const Egl &egl, streamerz::Textures &textures, uint32_t slot)
{
    const Pointer display = egl.display(), context = egl.context();
    const auto *id = static_cast<const uint32_t *>(gs_texture_get_obj(textures.drawn[slot]));
    if (!display || !context || !id)
        return false;
    const intptr_t none[] = {NOTHING};
    const Pointer image = egl.create(display, context, TEXTURE_2D,
                                     reinterpret_cast<Pointer>(static_cast<uintptr_t>(*id)), none);
    if (!image)
        return false;
    int format = 0, planes = 0;
    uint64_t modifier = 0;
    auto &plane = textures.planes[slot];
    // One plane only: a second one would be the card's own compression, which the reader may not know.
    const bool ok = egl.query(display, image, &format, &planes, &modifier) && planes == 1 &&
                    egl.get(display, image, &plane.file, &plane.stride, &plane.offset) && plane.file >= 0;
    egl.destroy(display, image);
    // Described once for all of them.
    const auto &first = textures.planes[0];
    if (!ok || (slot && (textures.format != static_cast<uint32_t>(format) || textures.modifier != modifier ||
                         first.stride != plane.stride || first.offset != plane.offset)))
        return false;
    textures.format = static_cast<uint32_t>(format);
    textures.modifier = modifier;
    return true;
}
} // namespace

namespace streamerz {
bool textures_make(Textures &textures, uint32_t width, uint32_t height)
{
    Egl egl;
    bool ok = gs_get_device_type() == GS_DEVICE_OPENGL && egl.load();
    for (uint32_t slot = 0; ok && slot < SLOTS; slot++) {
        // Drivers name only plain formats for other programs, not the sRGB ones OBS draws in.
        textures.drawn[slot] = gs_texture_create(width, height, GS_RGBA_UNORM, 1, nullptr, GS_RENDER_TARGET);
        ok = textures.drawn[slot] && name_texture(egl, textures, slot);
    }
    if (!ok)
        textures_free(textures);
    return ok;
}

void textures_free(Textures &textures)
{
    close_files(textures);
    for (auto &texture : textures.drawn) {
        gs_texture_destroy(texture);
        texture = nullptr;
    }
}

bool textures_send(Textures &textures, const char *path)
{
    bool sent = false;
    sockaddr_un to{};
    to.sun_family = AF_UNIX;
    struct stat file {};
    // Only a socket of this same user: the picture is for nobody else.
    if (*path == '/' && strlen(path) < sizeof to.sun_path && !lstat(path, &file) && S_ISSOCK(file.st_mode) &&
        file.st_uid == geteuid()) {
        strcpy(to.sun_path, path);
        // Never waits: this runs while OBS answers a request.
        const int line = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
        ucred peer{};
        socklen_t size = sizeof peer;
        if (line >= 0 && !connect(line, reinterpret_cast<sockaddr *>(&to), sizeof to) &&
            !getsockopt(line, SOL_SOCKET, SO_PEERCRED, &peer, &size) && peer.uid == geteuid()) {
            int files[SLOTS];
            for (uint32_t slot = 0; slot < SLOTS; slot++)
                files[slot] = textures.planes[slot].file;
            char mark = 'S';
            iovec text{&mark, 1};
            alignas(cmsghdr) char room[CMSG_SPACE(sizeof files)] = {};
            msghdr message{};
            message.msg_iov = &text;
            message.msg_iovlen = 1;
            message.msg_control = room;
            message.msg_controllen = sizeof room;
            cmsghdr *head = CMSG_FIRSTHDR(&message);
            head->cmsg_level = SOL_SOCKET;
            head->cmsg_type = SCM_RIGHTS;
            head->cmsg_len = CMSG_LEN(sizeof files);
            memcpy(CMSG_DATA(head), files, sizeof files);
            sent = sendmsg(line, &message, MSG_NOSIGNAL) == 1;
        }
        if (line >= 0)
            close(line);
    }
    close_files(textures);
    return sent;
}
} // namespace streamerz
#else
namespace streamerz {
bool textures_make(Textures &, uint32_t, uint32_t)
{
    return false;
}
void textures_free(Textures &) {}
bool textures_send(Textures &, const char *)
{
    return false;
}
} // namespace streamerz
#endif
