#include <jni.h>
#include <cstdint>
#include <vector>
#include "n64_renderer/rdp_framebuffer.h"

extern "C" JNIEXPORT jintArray JNICALL
Java_com_m64plus_app_RdpDiagnosticBridge_nativeRenderFillCycleTest(
    JNIEnv* env, jobject, jint requestedWidth, jint requestedHeight) {
    if (!env || requestedWidth < 16 || requestedHeight < 16 ||
        requestedWidth > 512 || requestedHeight > 512)
        return env ? env->NewIntArray(0) : nullptr;

    const uint32_t width = static_cast<uint32_t>(requestedWidth);
    const uint32_t height = static_cast<uint32_t>(requestedHeight);
    std::vector<uint8_t> rdram(static_cast<size_t>(width) * height * 4u, 0);

    n64vk::rdp::ImageState image{};
    image.format = 0;
    image.size = 3;
    image.width = static_cast<uint16_t>(width);
    image.address = 0;

    n64vk::rdp::FramebufferView framebuffer{};
    if (!n64vk::rdp::create_framebuffer_view(
            rdram.data(), rdram.size(), image, &framebuffer))
        return env->NewIntArray(0);

    n64vk::rdp::ScissorState scissor{};
    scissor.xl = static_cast<uint16_t>(width * 4u);
    scissor.yl = static_cast<uint16_t>(height * 4u);

    for (uint32_t y = 0; y < height; ++y)
        for (uint32_t x = 0; x < width; ++x)
            if (!n64vk::rdp::write_framebuffer_pixel(
                    framebuffer, x, y, n64vk::rdp::Rgba8{18, 28, 46, 255}))
                return env->NewIntArray(0);

    const auto draw_rect = [&](uint32_t left, uint32_t top,
                               uint32_t right, uint32_t bottom,
                               uint32_t rgba) -> bool {
        n64vk::rdp::RectangleState rect{};
        rect.xl = static_cast<uint16_t>(left * 4u);
        rect.xh = static_cast<uint16_t>(right * 4u);
        rect.yh = static_cast<uint16_t>(top * 4u);
        rect.yl = static_cast<uint16_t>(bottom * 4u);
        return n64vk::rdp::rasterize_fill_rectangle(
            framebuffer, rect, scissor, rgba);
    };

    const uint32_t left = width / 10u, right = width - left;
    const uint32_t top = height / 8u, bottom = height - top;
    if (!draw_rect(left, top, right, bottom, 0xe84b68ffu) ||
        !draw_rect(left + width / 12u, top + height / 7u,
                   right - width / 12u, bottom - height / 7u, 0xf2bf55ffu) ||
        !draw_rect(left + width / 5u, top + height / 3u,
                   right - width / 5u, bottom - height / 3u, 0x35a985ffu) ||
        !draw_rect(left + width / 5u, top + height / 3u,
                   right - width / 5u, top + height / 3u + 4u, 0x18304cffu))
        return env->NewIntArray(0);

    std::vector<jint> pixels(static_cast<size_t>(width) * height);
    for (uint32_t y = 0; y < height; ++y) {
        for (uint32_t x = 0; x < width; ++x) {
            n64vk::rdp::Rgba8 color{};
            if (!n64vk::rdp::read_framebuffer_pixel(framebuffer, x, y, &color))
                return env->NewIntArray(0);
            pixels[static_cast<size_t>(y) * width + x] =
                static_cast<jint>((static_cast<uint32_t>(color.a) << 24u) |
                                  (static_cast<uint32_t>(color.r) << 16u) |
                                  (static_cast<uint32_t>(color.g) << 8u) |
                                  static_cast<uint32_t>(color.b));
        }
    }

    jintArray output = env->NewIntArray(static_cast<jsize>(pixels.size()));
    if (output && !pixels.empty())
        env->SetIntArrayRegion(output, 0, static_cast<jsize>(pixels.size()), pixels.data());
    return output;
}
