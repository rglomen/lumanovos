// LumanovOS System Monitor

#include "libs/animation/animator.h"
#include "libs/core/event.h"
#include "libs/core/window.h"
#include "libs/text/font_manager.h"
#include "libs/theme/theme.h"


#include <fstream>
#include <sstream>
#include <string>
#include <vector>

using namespace LUI;

struct SystemStats {
  double cpuUsage = 0;
  double memTotal = 0;
  double memUsed = 0;
  double diskTotal = 0;
  double diskUsed = 0;
};

SystemStats getSystemStats() {
  SystemStats stats;

  // CPU - simplified
  std::ifstream loadavg("/proc/loadavg");
  if (loadavg.is_open()) {
    double load1;
    loadavg >> load1;
    stats.cpuUsage = load1 * 25; // Rough approximation
    if (stats.cpuUsage > 100)
      stats.cpuUsage = 100;
  }

  // Memory
  std::ifstream meminfo("/proc/meminfo");
  if (meminfo.is_open()) {
    std::string line;
    double memTotal = 0, memFree = 0, buffers = 0, cached = 0;

    while (std::getline(meminfo, line)) {
      if (line.find("MemTotal:") == 0) {
        sscanf(line.c_str(), "MemTotal: %lf", &memTotal);
      } else if (line.find("MemFree:") == 0) {
        sscanf(line.c_str(), "MemFree: %lf", &memFree);
      } else if (line.find("Buffers:") == 0) {
        sscanf(line.c_str(), "Buffers: %lf", &buffers);
      } else if (line.find("Cached:") == 0 &&
                 line.find("SwapCached") == std::string::npos) {
        sscanf(line.c_str(), "Cached: %lf", &cached);
      }
    }

    stats.memTotal = memTotal / 1024 / 1024; // GB
    double available = memFree + buffers + cached;
    stats.memUsed = (memTotal - available) / 1024 / 1024;
  }

  // Disk - simplified, just show dummy data on non-Linux
  stats.diskTotal = 100;
  stats.diskUsed = 45;

  return stats;
}

void drawProgressBar(cairo_t *cr, const Rect &rect, double progress,
                     const Color &color) {
  const Theme &theme = CurrentTheme;

  // Background
  Renderer::fillRoundedRect(cr, rect, 4, theme.background);

  // Fill
  if (progress > 0) {
    Rect fillRect = {rect.x, rect.y, rect.width * progress, rect.height};
    Renderer::fillRoundedRect(cr, fillRect, 4, color);
  }

  // Border
  Renderer::strokeRoundedRect(cr, rect, 4, theme.border, 1);
}

void drawCursor(cairo_t *cr, double x, double y) {
  cairo_save(cr);
  cairo_translate(cr, x, y);
  cairo_move_to(cr, 0, 0);
  cairo_line_to(cr, 0, 18);
  cairo_line_to(cr, 6, 12);
  cairo_line_to(cr, 12, 12);
  cairo_close_path(cr);
  cairo_set_source_rgb(cr, 1, 1, 1);
  cairo_fill_preserve(cr);
  cairo_set_source_rgb(cr, 0, 0, 0);
  cairo_set_line_width(cr, 1.5);
  cairo_stroke(cr);
  cairo_restore(cr);
}

int main() {
  Window window;
  WindowConfig config;
  config.width = 400;
  config.height = 300;
  config.title = "Sistem Monitörü";

  if (!window.create(config))
    return 1;
  SDL_ShowCursor(SDL_DISABLE);

  Fonts.init(window.getCairo());

  SystemStats stats = getSystemStats();
  double updateTimer = 0;

  // Animated values
  double animCpu = 0, animMem = 0, animDisk = 0;

  Uint32 lastTime = SDL_GetTicks();

  while (window.isOpen()) {
    Uint32 currentTime = SDL_GetTicks();
    double dt = (currentTime - lastTime) / 1000.0;
    lastTime = currentTime;

    SDL_Event event;
    while (SDL_PollEvent(&event)) {
      window.handleEvent(event);
    }

    Animate.update(dt);

    // Update stats every 2 seconds
    updateTimer += dt;
    if (updateTimer >= 2.0) {
      updateTimer = 0;
      stats = getSystemStats();

      Animate.animate(&animCpu, stats.cpuUsage / 100.0, 0.5);
      if (stats.memTotal > 0) {
        Animate.animate(&animMem, stats.memUsed / stats.memTotal, 0.5);
      }
      Animate.animate(&animDisk, stats.diskUsed / stats.diskTotal, 0.5);
    }

    // Initial animation
    if (animCpu == 0 && animMem == 0 && animDisk == 0) {
      Animate.animate(&animCpu, stats.cpuUsage / 100.0, 0.8, Easing::outQuad);
      if (stats.memTotal > 0) {
        Animate.animate(&animMem, stats.memUsed / stats.memTotal, 0.8,
                        Easing::outQuad);
      }
      Animate.animate(&animDisk, stats.diskUsed / stats.diskTotal, 0.8,
                      Easing::outQuad);
    }

    int w = window.getWidth();
    int h = window.getHeight();

    window.beginFrame();
    cairo_t *cr = window.getCairo();

    // Background
    Renderer::fillRect(cr, {0, 0, (double)w, (double)h}, CurrentTheme.windowBg);

    // Title bar
    Renderer::fillRect(cr, {0, 0, (double)w, 32}, CurrentTheme.windowHeader);

    TextStyle titleStyle;
    titleStyle.fontSize = 14;
    titleStyle.fontFamily = "Sans";
    titleStyle.weight = FontWeight::Medium;
    titleStyle.color = CurrentTheme.textPrimary;
    Fonts.drawText(cr, "Sistem Monitörü", 15, 8, titleStyle);

    TextStyle labelStyle;
    labelStyle.fontSize = 13;
    labelStyle.fontFamily = "Sans";
    labelStyle.color = CurrentTheme.textPrimary;

    TextStyle valueStyle;
    valueStyle.fontSize = 12;
    valueStyle.fontFamily = "Sans";
    valueStyle.color = CurrentTheme.textSecondary;

    double y = 55;
    double barWidth = w - 120;

    // CPU
    Fonts.drawText(cr, "CPU", 20, y, labelStyle);
    drawProgressBar(cr, {100, y - 2, barWidth, 20}, animCpu,
                    CurrentTheme.accent);

    char cpuText[32];
    snprintf(cpuText, sizeof(cpuText), "%.0f%%", stats.cpuUsage);
    Fonts.drawText(cr, cpuText, w - 50, y, valueStyle);
    y += 50;

    // Memory
    Fonts.drawText(cr, "RAM", 20, y, labelStyle);
    drawProgressBar(cr, {100, y - 2, barWidth, 20}, animMem,
                    CurrentTheme.success);

    char memText[32];
    snprintf(memText, sizeof(memText), "%.1f/%.1f GB", stats.memUsed,
             stats.memTotal);
    Fonts.drawText(cr, memText, w - 80, y, valueStyle);
    y += 50;

    // Disk
    Fonts.drawText(cr, "Disk", 20, y, labelStyle);
    drawProgressBar(cr, {100, y - 2, barWidth, 20}, animDisk,
                    CurrentTheme.warning);

    char diskText[32];
    snprintf(diskText, sizeof(diskText), "%.0f/%.0f GB", stats.diskUsed,
             stats.diskTotal);
    Fonts.drawText(cr, diskText, w - 80, y, valueStyle);

    int mx, my;
    SDL_GetMouseState(&mx, &my);
    drawCursor(cr, mx, my);

    window.endFrame();
  }

  return 0;
}
