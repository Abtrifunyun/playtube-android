// Linux: the CPU frame as one texture drawn by a GLSL quad (Mesa compiles shaders; the PS4 does not, see
// ps4/present_ps4.cpp); a video layer is a second texture drawn letterboxed under it.
#include <GLES2/gl2.h>

#include <algorithm>

#include "core/log.hpp"
#include "platform/platform.hpp"
#include "render/composite.hpp"

namespace playtube::platform {

namespace {

constexpr const char* kVertex =
    "attribute vec4 a_vertex;\n"  // clip-space position, texture coordinates
    "varying vec2 v_uv;\n"
    "void main() {\n"
    "    v_uv = a_vertex.zw;\n"
    "    gl_Position = vec4(a_vertex.xy, 0.0, 1.0);\n"
    "}\n";

constexpr const char* kFragment =
    "precision mediump float;\n"
    "varying vec2 v_uv;\n"
    "uniform sampler2D u_frame;\n"
    "void main() { gl_FragColor = texture2D(u_frame, v_uv); }\n";

struct Presenter {
    GLuint program = 0;
    GLuint texture = 0;
    GLuint video = 0;
    int videoWidth = 0;
    int videoHeight = 0;
    GLuint buffer = 0;
    GLint position = -1;
    GLint sampler = -1;
    int width = 0;
    int height = 0;
    bool failed = false;
};

Presenter gPresenter;

GLuint compile(GLenum type, const char* source) {
    const GLuint shader = glCreateShader(type);
    glShaderSource(shader, 1, &source, nullptr);
    glCompileShader(shader);
    GLint ok = 0;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (ok == 0) {
        char info[512] = {};
        glGetShaderInfoLog(shader, sizeof(info) - 1, nullptr, info);
        PF_LOG_ERROR("present: shader does not compile: %s", info);
        glDeleteShader(shader);
        return 0;
    }
    return shader;
}

void allocateFrame(Presenter& p, int width, int height) {
    if (p.texture == 0) {
        glGenTextures(1, &p.texture);
    }
    glBindTexture(GL_TEXTURE_2D, p.texture);
#ifdef __ANDROID__
    constexpr GLint kFilter = GL_LINEAR;
#else
    constexpr GLint kFilter = GL_NEAREST;
#endif
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, kFilter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, kFilter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    p.width = width;
    p.height = height;
}

bool setup(Presenter& p, int width, int height) {
    const GLuint vertex = compile(GL_VERTEX_SHADER, kVertex);
    const GLuint fragment = compile(GL_FRAGMENT_SHADER, kFragment);
    if (vertex == 0 || fragment == 0) {
        return false;
    }
    p.program = glCreateProgram();
    glAttachShader(p.program, vertex);
    glAttachShader(p.program, fragment);
    glLinkProgram(p.program);
    glDeleteShader(vertex);
    glDeleteShader(fragment);
    GLint linked = 0;
    glGetProgramiv(p.program, GL_LINK_STATUS, &linked);
    if (linked == 0) {
        PF_LOG_ERROR("present: program does not link");
        return false;
    }
    p.position = glGetAttribLocation(p.program, "a_vertex");
    p.sampler = glGetUniformLocation(p.program, "u_frame");
    glGenBuffers(1, &p.buffer);
    allocateFrame(p, width, height);
    return p.position >= 0;
}

// A textured quad from (left, top) to (right, bottom) in clip space (y up).
void drawQuad(const Presenter& p, GLuint texture, float left, float top, float right, float bottom) {
    const float data[16] = {left, top, 0, 0, right, top, 1, 0, left, bottom, 0, 1, right, bottom, 1, 1};
    glBindTexture(GL_TEXTURE_2D, texture);
    glBindBuffer(GL_ARRAY_BUFFER, p.buffer);
    glBufferData(GL_ARRAY_BUFFER, sizeof(data), data, GL_STREAM_DRAW);
    glEnableVertexAttribArray(static_cast<GLuint>(p.position));
    glVertexAttribPointer(static_cast<GLuint>(p.position), 4, GL_FLOAT, GL_FALSE, 0, nullptr);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glDisableVertexAttribArray(static_cast<GLuint>(p.position));
    glBindBuffer(GL_ARRAY_BUFFER, 0);
}

void placeVideo(Presenter& p, GLuint texture, const VideoLayer& video, int screenWidth, int screenHeight) {
    const float sw = static_cast<float>(screenWidth);
    const float sh = static_cast<float>(screenHeight);
    const float ax = video.placed ? video.left * sw : 0;
    const float ay = video.placed ? video.top * sh : 0;
    const float aw = video.placed ? video.width01 * sw : sw;
    const float ah = video.placed ? video.height01 * sh : sh;
    const render::Box box = render::videoBox(video.width, video.height, static_cast<int>(aw), static_cast<int>(ah),
                                             video.fit, video.scale);
    const bool cut = video.placed;
    if (cut) {
        GLint view[4] = {0, 0, 0, 0};
        glGetIntegerv(GL_VIEWPORT, view);
        glEnable(GL_SCISSOR_TEST);
        glScissor(view[0] + static_cast<GLint>(ax), view[1] + static_cast<GLint>(sh - ay - ah), static_cast<GLsizei>(aw),
                  static_cast<GLsizei>(ah));
        if (video.above) {
            glClearColor(0, 0, 0, 1);
            glClear(GL_COLOR_BUFFER_BIT);
        }
    }
    const float x = ax + box.x;
    const float y = ay + box.y;
    drawQuad(p, texture, x / sw * 2 - 1, 1 - y / sh * 2, (x + box.width) / sw * 2 - 1, 1 - (y + box.height) / sh * 2);
    if (cut) {
        glDisable(GL_SCISSOR_TEST);
    }
}

void drawVideo(Presenter& p, const VideoLayer& video, int screenWidth, int screenHeight) {
    if (video.texture != 0 && video.width > 0 && video.height > 0) {
        placeVideo(p, video.texture, video, screenWidth, screenHeight);
        return;
    }
    if (video.rgb0 == nullptr || video.width <= 0 || video.height <= 0) {
        return;
    }
    if (p.video == 0) {
        glGenTextures(1, &p.video);
    }
    glBindTexture(GL_TEXTURE_2D, p.video);
    const bool fresh = p.videoWidth != video.width || p.videoHeight != video.height;
    if (fresh) {
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, video.width, video.height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        p.videoWidth = video.width;
        p.videoHeight = video.height;
    }
    if (video.changed || fresh) {
        glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, video.width, video.height, GL_RGBA, GL_UNSIGNED_BYTE, video.rgb0);
    }
    placeVideo(p, p.video, video, screenWidth, screenHeight);
}

struct Viewport {
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
};

Viewport fitFrame(int frameWidth, int frameHeight, Size screen) {
    if (frameWidth <= 0 || frameHeight <= 0 || screen.width <= 0 || screen.height <= 0) {
        return {0, 0, screen.width, screen.height};
    }
    if (screen.width * frameHeight > screen.height * frameWidth) {
        const int fitted = screen.height * frameWidth / frameHeight;
        return {(screen.width - fitted) / 2, 0, fitted, screen.height};
    }
    const int fitted = screen.width * frameHeight / frameWidth;
    return {0, (screen.height - fitted) / 2, screen.width, fitted};
}

struct Shown {
    Viewport view;
    Size screen;
    int frameWidth = 0;
    int frameHeight = 0;
};

Shown gShown;

}  // namespace

bool windowToFrame(float nx, float ny, float& x, float& y) {
    const Shown& s = gShown;
    if (s.view.width <= 0 || s.view.height <= 0 || s.frameWidth <= 0 || s.frameHeight <= 0) {
        x = 0;
        y = 0;
        return false;
    }
    const float px = nx * static_cast<float>(s.screen.width) - static_cast<float>(s.view.x);
    const float py = ny * static_cast<float>(s.screen.height) - static_cast<float>(s.view.y);
    const float viewWidth = static_cast<float>(s.view.width);
    const float viewHeight = static_cast<float>(s.view.height);
    const bool inside = px >= 0 && py >= 0 && px < viewWidth && py < viewHeight;
    const float frameWidth = static_cast<float>(s.frameWidth);
    const float frameHeight = static_cast<float>(s.frameHeight);
    x = std::clamp(px / viewWidth * frameWidth, 0.0f, frameWidth - 1);
    y = std::clamp(py / viewHeight * frameHeight, 0.0f, frameHeight - 1);
    return inside;
}

void resetPresenter() { gPresenter = Presenter{}; }

void presentFrame(const std::uint8_t* rgba, int width, int height, bool changed, const VideoLayer* video, int dirtyY0,
                  int dirtyY1) {
    Presenter& p = gPresenter;
    if (p.failed) {
        swap();
        return;
    }
    if (p.program == 0 || p.width != width || p.height != height) {
        if (p.program != 0) {
            allocateFrame(p, width, height);
        } else if (!setup(p, width, height)) {
            p.failed = true;
            swap();
            return;
        }
        changed = true;
        dirtyY0 = 0;
        dirtyY1 = height;
    }
    const Size size = drawableSize();
    const Viewport view = fitFrame(width, height, size);
    const bool bars = view.width != size.width || view.height != size.height;
    gShown = {view, size, width, height};
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(view.x, view.y, view.width, view.height);
    glDisable(GL_BLEND);
    glDisable(GL_STENCIL_TEST);
    glDisable(GL_CULL_FACE);
    glDisable(GL_SCISSOR_TEST);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, p.texture);
    if (changed) {
        const int y0 = std::clamp(dirtyY0, 0, height);
        const int y1 = dirtyY1 < 0 ? height : std::clamp(dirtyY1, 0, height);
        if (y1 > y0) {
            glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, y0, width, y1 - y0, GL_RGBA, GL_UNSIGNED_BYTE,
                            rgba + static_cast<std::size_t>(y0) * static_cast<std::size_t>(width) * 4u);
        }
    }
    glUseProgram(p.program);
    glUniform1i(p.sampler, 0);
    if (video != nullptr || bars) {
        glClearColor(0, 0, 0, 1);
        glClear(GL_COLOR_BUFFER_BIT);
    }
    const bool above = video != nullptr && video->above;
    if (video != nullptr && !above) {
        drawVideo(p, *video, view.width, view.height);
        glEnable(GL_BLEND);
        glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);  // the UI frame is premultiplied
    }
    drawQuad(p, p.texture, -1, 1, 1, -1);
    glDisable(GL_BLEND);
    if (above) {
        drawVideo(p, *video, view.width, view.height);
    }
    swap();
}

}  // namespace playtube::platform
