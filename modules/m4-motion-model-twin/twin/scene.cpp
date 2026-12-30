#include "scene.hpp"

#include <raymath.h>
#include <rlgl.h>

#include <thread>

#include "bake.hpp"
#include "shading.hpp"

namespace m4 {

namespace {

constexpr int MOST_MOVING = 150000, MOST_OF_HAND = 60000;
constexpr float SPEED = 150;  // how far the earlier pictures of the ball move away (mm/s)
constexpr int GL_SHORT = 0x1402;

#ifdef GRAPHICS_API_OPENGL_ES3  // phones
#define VERSION "#version 300 es\nprecision highp float;\n"
#else
#define VERSION "#version 330\n"
#endif

const char* const VERTEX = VERSION R"(
layout(location = 0) in vec3 a_place;
layout(location = 1) in vec3 a_normal;
layout(location = 2) in vec4 a_paint;
layout(location = 3) in vec4 a_surface;
layout(location = 4) in vec4 a_light;
uniform mat4 to_screen;
out vec3 place; out vec3 normal; out vec4 paint; out vec4 surface; out vec4 light;
void main() {
    place = a_place; normal = a_normal; paint = a_paint; surface = a_surface; light = a_light;
    gl_Position = to_screen * vec4(a_place, 1.0);
})";
const std::string FRAGMENT = std::string(VERSION R"(
in vec3 place; in vec3 normal; in vec4 paint; in vec4 surface; in vec4 light;
uniform vec3 eye; uniform vec4 board_place; uniform sampler2D paper, plank;
out vec4 result;
vec2 paper_light(vec2 at) { vec2 c = texture(paper, at).rg; return c * c; }
vec3 board(vec3 p) {
    vec2 at = vec2(p.x - board_place.x + 9.0 - p.z, p.y - board_place.y) / board_place.zw;
    return texture(plank, at).rgb;
}
)") + SHADING;

// Draws the wood once, from a triangle that covers the whole picture.
const char* const PLANK_VERTEX = VERSION R"(
out vec2 at;
void main() {
    at = vec2(gl_VertexID == 1 ? 2.0 : 0.0, gl_VertexID == 2 ? 2.0 : 0.0);
    gl_Position = vec4(at * 2.0 - 1.0, 0.0, 1.0);
})";
const std::string PLANK =
    std::string(VERSION "in vec2 at; uniform vec4 board_place; out vec4 result;\n") + WOOD_TEXT +
    R"(
void main() { result = vec4(wood(vec3(board_place.xy + at * board_place.zw, 9.0)), 1.0); })";

}  // namespace

void Buffer::create(const Vertex* vertices, int count, bool changes) {
    array_ = rlLoadVertexArray();
    rlEnableVertexArray(array_);
    buffer_ = rlLoadVertexBuffer(vertices, count * int(sizeof(Vertex)), changes);
    auto field = [](int place, int size, int type, size_t offset) {
        rlSetVertexAttribute(place, size, type, type != RL_FLOAT, sizeof(Vertex), int(offset));
        rlEnableVertexAttribute(place);
    };
    field(0, 3, RL_FLOAT, offsetof(Vertex, place));
    field(1, 3, GL_SHORT, offsetof(Vertex, normal));
    field(2, 4, RL_UNSIGNED_BYTE, offsetof(Vertex, rgba));
    field(3, 4, RL_UNSIGNED_BYTE, offsetof(Vertex, surface));
    field(4, 4, RL_UNSIGNED_BYTE, offsetof(Vertex, light));
    rlDisableVertexArray();
}
void Buffer::change(const Vertex* vertices, int count) {
    rlUpdateVertexBuffer(buffer_, vertices, count * int(sizeof(Vertex)), 0);
}
void Buffer::draw(int first, int end) const {
    if (end == first)
        return;
    rlEnableVertexArray(array_);
    rlDrawVertexArray(first, end - first);
    rlDisableVertexArray();
}

Scene::Scene(std::vector<Part> parts, const Model& model, bool with_hand)
    : parts_(std::move(parts)), model_(model), moving_(MOST_MOVING) {
    if (with_hand) {
        hand_space_.resize(MOST_OF_HAND);
        hand_.make(hand_space_.data(), MOST_OF_HAND, 3);
    }
    const int count = int(parts_.size());
    for (const Part& part : parts_) {
        low_ = std::min(low_, double(part.centre.y - part.size.y / 2));
        high_ = std::max(high_, double(part.centre.y + part.size.y / 2));
        if (is(part, "ball"))
            ball_radius_ = part.size.x / 2;
        if (is(part, "board")) {
            board_place_[0] = part.centre.x - part.size.x / 2;
            board_place_[1] = part.centre.y - part.size.y / 2;
            board_place_[2] = part.size.x + part.size.z;
            board_place_[3] = part.size.y;
        }
    }
    std::vector<Vertex> still(400000);
    Shapes shapes(still.data(), int(still.size()));
    add_rig(shapes, parts_.data(), count);
    rig_end_ = shapes.count;
    bake(still);
    shapes.piece = 1e9f;
    add_marks(shapes, parts_.data(), count);
    marks_end_ = shapes.count;
    add_paper(shapes, paper_under(parts_.data(), count));
    paper_end_ = shapes.count;
    add_glass(shapes, parts_.data(), count);
    glass_end_ = shapes.count;

    auto program = [](const char* colour) {
        const std::string text = FRAGMENT + "void main() { result = " + colour + "; }";
        return rlLoadShaderCode(VERTEX, text.c_str());
    };
    paper_ = program("shade_paper()");
    thin_ = program("shade_thin(eye)");
    glass_ = program("shade_glass(eye)");
    solid_ = program("shade_solid(eye)");
    rig_.create(still.data(), shapes.count, false);
    changing_.create(moving_.data(), MOST_MOVING, true);
    if (board_place_[3] > 0)
        saw_board();
}

void Scene::bake(std::vector<Vertex>& still) {
    constexpr int DIRECTIONS = 256, DEPTH = 512, PICTURE = 256;
    std::vector<LitPoint> points;
    for (int i = 0; i < rig_end_; ++i)
        points.push_back({still[i].place, normal_of(still[i]), 0, 0, 0});
    const Paper paper = paper_under(parts_.data(), int(parts_.size()));
    for (int v = 0; v < PICTURE; ++v) {
        for (int u = 0; u < PICTURE; ++u) {
            LitPoint point{};
            point.place = paper.at((u + 0.5f) / PICTURE, (v + 0.5f) / PICTURE, point.normal);
            points.push_back(point);
        }
    }

    const int workers = std::clamp(int(std::thread::hardware_concurrency()), 1, 8);
    std::vector<std::vector<LitPoint>> results(workers, points);
    std::vector<std::thread> threads;
    for (int w = 0; w < workers; ++w) {
        threads.emplace_back([&, w] {
            std::vector<float> depth(DEPTH * DEPTH);
            Bake one(depth.data(), DEPTH, {60, float(middle()), 0}, float(extent()) * 0.56f);
            for (int i = w; i < DIRECTIONS; i += workers)
                one.light(i, DIRECTIONS, still.data(), rig_end_, results[w].data(),
                          int(points.size()));
        });
    }
    for (std::thread& thread : threads)
        thread.join();
    for (const auto& part : results) {
        for (size_t i = 0; i < points.size(); ++i) {
            points[i].lamp += part[i].lamp;
            points[i].around += part[i].around;
            points[i].most_around += part[i].most_around;
        }
    }
    Bake::finish(points.data(), int(points.size()));

    for (int i = 0; i < rig_end_; ++i) {
        still[i].light[0] = uint8_t(std::min(1.0f, points[i].lamp) * 255);
        still[i].light[1] = uint8_t(std::min(1.0f, points[i].around) * 255);
    }
    // Soften what is left of the single directions.
    for (int round = 0; round < 3; ++round) {
        const std::vector<LitPoint> from(points.begin() + rig_end_, points.end());
        for (int v = 1; v + 1 < PICTURE; ++v) {
            for (int u = 1; u + 1 < PICTURE; ++u) {
                LitPoint& to = points[rig_end_ + v * PICTURE + u];
                to.lamp = to.around = 0;
                for (int k = 0; k < 9; ++k) {
                    const LitPoint& near = from[(v + k / 3 - 1) * PICTURE + u + k % 3 - 1];
                    to.lamp += near.lamp / 9;
                    to.around += near.around / 9;
                }
            }
        }
    }
    std::vector<uint8_t> picture;  // square roots: they keep the dark parts finer
    auto byte = [](float share) {
        return uint8_t(std::sqrt(std::clamp(share, 0.0f, 1.0f)) * 255 + 0.5f);
    };
    for (size_t i = rig_end_; i < points.size(); ++i) {
        const float facing = std::max(0.0f, dot(points[i].normal, LAMP));
        picture.insert(picture.end(),
                       {byte(points[i].lamp * facing), byte(points[i].around), 0, 255});
    }
    paper_light_ =
        rlLoadTexture(picture.data(), PICTURE, PICTURE, RL_PIXELFORMAT_UNCOMPRESSED_R8G8B8A8, 1);
    rlTextureParameters(paper_light_, RL_TEXTURE_MIN_FILTER, RL_TEXTURE_FILTER_LINEAR);
    rlTextureParameters(paper_light_, RL_TEXTURE_MAG_FILTER, RL_TEXTURE_FILTER_LINEAR);
    rlTextureParameters(paper_light_, RL_TEXTURE_WRAP_S, RL_TEXTURE_WRAP_CLAMP);
    rlTextureParameters(paper_light_, RL_TEXTURE_WRAP_T, RL_TEXTURE_WRAP_CLAMP);
}

void Scene::saw_board() {
    int width = 512, height = 4096, mipmaps = 1;
    board_ = rlLoadTexture(nullptr, width, height, RL_PIXELFORMAT_UNCOMPRESSED_R8G8B8A8, 1);
    const unsigned frame = rlLoadFramebuffer();
    rlFramebufferAttach(frame, board_, RL_ATTACHMENT_COLOR_CHANNEL0, RL_ATTACHMENT_TEXTURE2D, 0);
    const unsigned shader = rlLoadShaderCode(PLANK_VERTEX, PLANK.c_str());
    rlDrawRenderBatchActive();
    rlEnableFramebuffer(frame);
    rlViewport(0, 0, width, height);
    rlEnableShader(shader);
    rlSetUniform(rlGetLocationUniform(shader, "board_place"), board_place_, RL_SHADER_UNIFORM_VEC4,
                 1);
    const unsigned nothing = rlLoadVertexArray();
    rlEnableVertexArray(nothing);
    rlDrawVertexArray(0, 3);
    rlDisableVertexArray();
    rlDisableShader();
    rlDisableFramebuffer();
    rlViewport(0, 0, GetRenderWidth(), GetRenderHeight());
    rlUnloadShaderProgram(shader);
    rlGenTextureMipmaps(board_, width, height, RL_PIXELFORMAT_UNCOMPRESSED_R8G8B8A8, &mipmaps);
    rlTextureParameters(board_, RL_TEXTURE_MIN_FILTER, RL_TEXTURE_FILTER_MIP_LINEAR);
    rlTextureParameters(board_, RL_TEXTURE_MAG_FILTER, RL_TEXTURE_FILTER_LINEAR);
    rlTextureParameters(board_, RL_TEXTURE_FILTER_ANISOTROPIC, 8);
}

// The last seconds: the ways of the target, of the model and of the hand as lines, and every 250 ms
// a picture of the ball. All of it moves to the left as time goes on, and fades.
namespace {

constexpr float TUBE = 27;  // everything begins at the wall of the tube

float flight_length(float seen) {
    return std::min(1000.0f, seen * 0.95f);
}

}  // namespace

void Scene::draw_ways(Shapes& shapes, const RigData& data, double now, float seen,
                      float thinnest) const {
    constexpr double STEP = 25;
    const float end = flight_length(seen);
    const double oldest = now - end / SPEED * 1000;
    auto x = [&](double t) {
        return -float((now - t) / 1000) * SPEED;
    };
    auto cover = [&](float at) {
        return std::clamp(1 + at / end, 0.0f, 1.0f);
    };
    for (int mm = 0; mm <= 1000; mm += 100) {  // the scale
        shapes.line({-end, float(mm), 0}, {-TUBE, float(mm), 0}, std::max(0.8f, thinnest), 0xffffff,
                    0.0f, mm % 500 ? 0.10f : 0.22f);
    }
    Heights before = data.heights_at(now);
    for (double t = now - STEP; t > oldest; t -= STEP) {
        const Heights here = data.heights_at(t);
        const float a = x(t), b = x(t + STEP);
        auto piece = [&](std::optional<double> from, std::optional<double> to, float width,
                         unsigned rgb) {
            if (from && to && b < -TUBE)
                shapes.line({a, float(*from), 0}, {b, float(*to), 0}, std::max(width, thinnest),
                            rgb, cover(a), cover(b));
        };
        piece(here.target, before.target, 2.2f, ORANGE_BALL);
        piece(here.ghost, before.ghost, 1.6f, SKY);
        if (hand_.all() > 0)
            piece(here.hand, before.hand, 2.0f, LILAC);
        before = here;
    }
}

void Scene::draw_flashes(Shapes& shapes, const RigData& data, double now, float seen) const {
    constexpr double EVERY = 250;
    const float end = flight_length(seen);
    const double oldest = now - end / SPEED * 1000;
    for (double t = std::ceil(oldest / EVERY) * EVERY; t < now; t += EVERY) {
        const float x = -float((now - t) / 1000) * SPEED;
        const auto height = data.heights_at(t).ball;
        if (height && x < -TUBE - ball_radius_)
            shapes.sphere({x, float(*height), 0}, ball_radius_,
                          {0xe9e8e3, 0, 0.36f, std::pow(1 + x / end, 1.2f), FLASH}, 12);
    }
}

void Scene::draw_air(Shapes& shapes, const View& view, double step) {
    if (!view.status || view.no_data)
        return;
    // The speed of the air as the model has it.
    const double rpm = view.status->bottom_rpm + model_.top_rpm(view.status->top_power);
    const double speed = model_.terminal_velocity * rpm / model_.hover_rpm;
    air_ += speed * step;
    const float strength = float(std::min(1.0, speed / model_.terminal_velocity)) * 0.30f;
    if (strength < 0.02f)
        return;
    for (int i = 0; i < 46; ++i) {
        const float turn = i * 2.39996f, radius = 21 * std::sqrt((i + 0.5f) / 46);
        const float y = float(std::fmod(air_ * (0.85 + 0.3 * (i * 7 % 11) / 11) + i * 383.0, 1000));
        const float length = 26 + float(i * 5 % 7) * 6;
        const Vec low{radius * cosine(turn), y, radius * sine(turn)};
        shapes.line(low, low + UP * std::min(length, 1000 - y), 0.9f, 0xffffff, 0, strength);
    }
}

// The hand's height, dotted from its middle finger to the tube.
void Scene::draw_level(Shapes& shapes, const View& view, float thinnest) const {
    constexpr float DOT = 5, STEP = 9;
    const float height = float(*view.hand);
    const Vec from{TUBE + 1, height, 4}, to{HandShape::TIP.x - 6, height, HandShape::TIP.z};
    const Vec way = to - from;
    const float length = std::sqrt(m4::dot(way, way));
    for (float at = 0; at + DOT <= length; at += STEP) {
        shapes.line(from + way * (at / length), from + way * ((at + DOT) / length),
                    std::max(2.0f, thinnest), LILAC, float(view.hand_cover),
                    float(view.hand_cover));
    }
}

void Scene::draw(const RigData& data, const View& view, double now, const Camera3D& camera,
                 double step, bool fine) {
    // Slowed down 20 times: at 50 turns a second nothing could be seen.
    if (view.status && !view.no_data) {
        bottom_angle_ -= float(view.status->bottom_rpm / 60 / 20 * step * TURN);
    }
    const bool aims = view.status && view.status->target && view.banner().empty();
    Moving moving{};
    moving.has_ball = view.ball.has_value();
    moving.has_ghost = view.ghost.has_value();
    moving.has_target = aims;
    moving.ball = float(view.ball.value_or(0));
    moving.ghost = float(view.ghost.value_or(0));
    moving.target = aims ? float(*view.status->target) : 0;
    moving.bottom_angle = bottom_angle_;
    moving.phase = view.game_phase();
    moving.zone = view.status ? view.status->game_zone.value_or(-9) : -9;
    moving.handle = handle ? &*handle : nullptr;
    moving.in_zone = view.status && view.status->game_in_zone.value_or(false);

    const int width = GetRenderWidth() * (fine ? 2 : 1);
    const int height = GetRenderHeight() * (fine ? 2 : 1);
    Shapes shapes(moving_.data(), MOST_MOVING);
    const bool has_hand = hand_.all() > 0 && view.hand && !view.no_data;
    const float cover = float(view.hand_cover);
    if (has_hand && cover >= 1)  // first: it is solid, as what add_moving() begins with
        hand_.add_skin(shapes, float(*view.hand), 1);
    const Ranges ends = add_moving(shapes, parts_.data(), int(parts_.size()), moving);
    const Vector3 away = Vector3Subtract(camera.position, camera.target);
    const float seen = 2 * Vector3Length(away) * std::tan(camera.fovy / 2 * DEG2RAD);
    draw_ways(shapes, data, now, seen, 1.2f * seen / height);
    if (has_hand)
        draw_level(shapes, view, 1.2f * seen / height);
    const int ways_end = shapes.count;
    draw_flashes(shapes, data, now, seen);
    if (has_hand) {
        if (cover < 1)
            hand_.add_skin(shapes, float(*view.hand), cover);
        hand_.add_sleeve(shapes, float(*view.hand), cover);
    }
    const int flashes_end = shapes.count;
    draw_air(shapes, view, step);
    const int air_end = shapes.count;
    changing_.change(moving_.data(), shapes.count);

    rlDrawRenderBatchActive();
    if (fine) {
        if (large_.texture.width != width || large_.texture.height != height) {
            UnloadRenderTexture(large_);
            large_ = LoadRenderTexture(width, height);
            SetTextureFilter(large_.texture, TEXTURE_FILTER_BILINEAR);
        }
        BeginTextureMode(large_);
        ClearBackground(BLACK);
    }
    rlEnableDepthTest();
    // shade() gives colours multiplied by their cover; solid things cover fully.
    rlSetBlendMode(RL_BLEND_ALPHA_PREMULTIPLY);
    rlActiveTextureSlot(1);
    rlEnableTexture(paper_light_);
    rlActiveTextureSlot(2);
    rlEnableTexture(board_);
    // From 100 mm to 100 m, past the end of the paper (shapes.hpp) wherever the camera is: how exactly
    // depth is drawn depends on the near end, the far one hardly matters.
    const Matrix to_screen = MatrixMultiply(
        MatrixLookAt(camera.position, camera.target, camera.up),
        MatrixPerspective(camera.fovy * DEG2RAD, double(width) / height, 100, 100000));
    const float ball[4] = {0, moving.ball, 0, moving.has_ball ? ball_radius_ : 0};
    const float dark_side = 0.36f * width;
    const float hand[2] = {has_hand ? float(*view.hand) : 0, has_hand ? cover : 0};
    auto use = [&](unsigned program) {
        rlEnableShader(program);
        auto give = [&](const char* name, const void* value, int type) {
            rlSetUniform(rlGetLocationUniform(program, name), value, type, 1);
        };
        const int paper = 1, plank = 2;
        rlSetUniformMatrix(rlGetLocationUniform(program, "to_screen"), to_screen);
        give("eye", &camera.position, RL_SHADER_UNIFORM_VEC3);
        give("ball", ball, RL_SHADER_UNIFORM_VEC4);
        give("hand", hand, RL_SHADER_UNIFORM_VEC2);
        give("dark_side", &dark_side, RL_SHADER_UNIFORM_FLOAT);
        give("board_place", board_place_, RL_SHADER_UNIFORM_VEC4);
        give("paper", &paper, RL_SHADER_UNIFORM_INT);
        give("plank", &plank, RL_SHADER_UNIFORM_INT);
    };
    draw_calls = 0;
    auto show = [&](const Buffer& buffer, int first, int end) {
        buffer.draw(first, end);
        ++draw_calls;
    };

    use(solid_);
    show(rig_, 0, marks_end_);
    show(changing_, 0, ends.solid);
    use(paper_);
    show(rig_, marks_end_, paper_end_);
    // What one sees through, from back to front: the earlier flight, the far wall of the tube, the
    // air and the model's ball, the near wall, the light around the LEDs.
    rlDisableDepthMask();
    use(thin_);
    show(changing_, ends.halo, ways_end);
    use(solid_);
    show(changing_, ways_end, flashes_end);
    use(glass_);
    rlSetCullFace(RL_CULL_FACE_FRONT);
    show(rig_, paper_end_, glass_end_);
    rlSetCullFace(RL_CULL_FACE_BACK);
    use(thin_);
    show(changing_, flashes_end, air_end);
    show(changing_, ends.solid, ends.ghost);
    use(glass_);
    show(rig_, paper_end_, glass_end_);
    use(thin_);
    show(changing_, ends.ghost, ends.halo);
    rlEnableDepthMask();
    rlDisableTexture();
    rlActiveTextureSlot(0);
    rlDisableShader();
    rlDisableDepthTest();
    if (fine) {
        EndTextureMode();
        rlDisableColorBlend();
        DrawTexturePro(large_.texture, {0, 0, float(width), -float(height)},
                       {0, 0, width / 2.0f, height / 2.0f}, {0, 0}, 0, WHITE);
        rlDrawRenderBatchActive();
        rlEnableColorBlend();
    }
    rlSetBlendMode(RL_BLEND_ALPHA);
}

}  // namespace m4
