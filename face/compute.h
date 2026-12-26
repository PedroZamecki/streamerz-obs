// SPDX-License-Identifier: GPL-3.0-or-later
// The models on OBS's own graphics card. Pictures never leave it: only the numbers that were found come back.
// It is made on the tracker's thread, used by the graphics thread, and shared by all cameras. Without a card that
// can, the processor's version does the work.
#pragma once
#include "tracking.h"
#include <atomic>
#include <memory>
#include <mutex>
#include <obs-module.h>
#ifdef _WIN32
#include <d3d11.h>
#else
#define GL_GLEXT_PROTOTYPES
#include <GL/gl.h>
#endif

namespace face
{
struct Plan;
void allow_software_card();

class Card
{
  public:
    // One card runs the models of faces, another the one that tells people from the room.
    enum Kind { Faces, People };

  private:
    const Kind kind;
    std::atomic<bool> made{false}, bad{false};
    std::once_flag once;
    std::unique_ptr<Plan> plan;
    // Where the jobs of each face end in the plan, then those of its expressions, and at last those that look for one.
    std::array<size_t, 2 * limit + 2> until{};
#ifdef _WIN32
    ID3D11Device *device = nullptr;
    ID3D11DeviceContext *context = nullptr;
    ID3D11ComputeShader *programs[12]{};
    std::vector<ID3D11Buffer *> steps;
    ID3D11Buffer *kept = nullptr, *room = nullptr;
    ID3D11ShaderResourceView *weights = nullptr;
    ID3D11UnorderedAccessView *work = nullptr;
#else
    void *display = nullptr, *context = nullptr;
    unsigned programs[12]{}, kept = 0, room = 0, steps = 0;
    size_t stride = 0;
#endif
    void build();
    void dispatch(size_t from, size_t to);
    bool able();
    void clear();

  public:
    // What one camera reads back from.
    struct Answer {
#ifdef _WIN32
        ID3D11Buffer *buffer = nullptr;
        ID3D11Texture2D *from = nullptr;
        ID3D11ShaderResourceView *view = nullptr;
#else
        unsigned buffer = 0;
#endif
        void clear();
    };

    // Where people are in one camera's picture, from 0 to 1. It is kept from picture to picture.
    struct Cutout {
        static constexpr unsigned w = 256, h = 144;
        gs_texture_t *mask = nullptr;
#ifdef _WIN32
        ID3D11Texture2D *own = nullptr;
        ID3D11UnorderedAccessView *view = nullptr;
#endif
        // Of a lost device only what isn't OBS's own.
        void lost();
        void clear();
    };

    // On the graphics thread.
    static std::shared_ptr<Card> shared(Kind kind = Faces);
    explicit Card(Kind kind = Faces);
    ~Card();
    // Takes a while: never on the graphics thread.
    void make() noexcept;
    bool ready() const { return made && !bad; }
    bool failed() const { return bad; }
    // The device is gone, and all that was on it.
    void lost();
    // On the graphics thread: looks at the cut-outs and has what it finds copied for `read`.
    bool run(gs_texture_t *cuts, const Frame &about, Answer &answer);
    // Once the card is done. The places are those of `Found`.
    const float *map(Answer &answer);
    void unmap(Answer &answer);
    // On the graphics thread: finds the people in a small copy of the picture. Nothing comes back, so what is drawn next
    // already has it.
    bool find(gs_texture_t *copy, Cutout &out);
};
} // namespace face
