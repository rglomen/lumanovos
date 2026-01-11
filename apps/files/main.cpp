// LumanovOS Files - File Manager Application

#include "libs/animation/animator.h"
#include "libs/core/event.h"
#include "libs/core/window.h"
#include "libs/text/font_manager.h"
#include "libs/theme/theme.h"
#include "libs/ui/button.h"
#include "libs/ui/label.h"
#include "libs/ui/listview.h"
#include "libs/ui/panel.h"
#include "libs/ui/widget.h"


#include <algorithm>
#include <dirent.h>
#include <string>
#include <sys/stat.h>
#include <vector>


using namespace LUI;

struct FileEntry {
  std::string name;
  bool isDir;
  size_t size;
};

std::vector<FileEntry> getDirectoryContents(const std::string &path) {
  std::vector<FileEntry> items;
  DIR *dir = opendir(path.c_str());

  if (dir) {
    struct dirent *ent;
    while ((ent = readdir(dir)) != nullptr) {
      if (strcmp(ent->d_name, ".") == 0)
        continue;

      FileEntry entry;
      entry.name = ent->d_name;
      entry.isDir = ent->d_type == DT_DIR;
      entry.size = 0;

      if (!entry.isDir) {
        std::string fullPath = path + "/" + entry.name;
        struct stat st;
        if (stat(fullPath.c_str(), &st) == 0) {
          entry.size = st.st_size;
        }
      }

      items.push_back(entry);
    }
    closedir(dir);
  }

  // Sort: directories first, then by name
  std::sort(items.begin(), items.end(),
            [](const FileEntry &a, const FileEntry &b) {
              if (a.isDir != b.isDir)
                return a.isDir > b.isDir;
              return a.name < b.name;
            });

  return items;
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
  config.width = 700;
  config.height = 500;
  config.title = "Dosya Yöneticisi";

  if (!window.create(config))
    return 1;
  SDL_ShowCursor(SDL_DISABLE);

  Fonts.init(window.getCairo());

  std::string currentPath = "/home";
  auto files = getDirectoryContents(currentPath);

  auto listView = std::make_shared<ListView>();

  auto refreshList = [&]() {
    listView->clearItems();
    for (const auto &file : files) {
      ListItem item;
      item.text = file.name;
      item.icon = file.isDir ? "📁" : "📄";
      item.iconColor =
          file.isDir ? Color(0, 122, 255) : CurrentTheme.textSecondary;
      listView->addItem(item);
    }
  };
  refreshList();

  listView->onItemDoubleClicked = [&](int index) {
    if (index >= 0 && index < (int)files.size()) {
      const FileEntry &entry = files[index];
      if (entry.isDir) {
        if (entry.name == "..") {
          size_t pos = currentPath.find_last_of('/');
          if (pos == 0)
            currentPath = "/";
          else
            currentPath = currentPath.substr(0, pos);
        } else {
          if (currentPath == "/")
            currentPath = "/" + entry.name;
          else
            currentPath = currentPath + "/" + entry.name;
        }
        files = getDirectoryContents(currentPath);
        refreshList();
      }
    }
  };

  Uint32 lastTime = SDL_GetTicks();

  while (window.isOpen()) {
    Uint32 currentTime = SDL_GetTicks();
    double dt = (currentTime - lastTime) / 1000.0;
    lastTime = currentTime;

    SDL_Event event;
    while (SDL_PollEvent(&event)) {
      window.handleEvent(event);
      Input::handleEvent(event);
      listView->handleEvent(event);
    }

    Input::update();
    Animate.update(dt);
    listView->update(dt);

    int w = window.getWidth();
    int h = window.getHeight();
    listView->setBounds({10, 70, (double)w - 20, (double)h - 80});

    window.beginFrame();
    cairo_t *cr = window.getCairo();

    // Background
    Renderer::fillRect(cr, {0, 0, (double)w, (double)h}, CurrentTheme.windowBg);

    // Title bar area
    Renderer::fillRect(cr, {0, 0, (double)w, 32}, CurrentTheme.windowHeader);

    TextStyle titleStyle;
    titleStyle.fontSize = 14;
    titleStyle.fontFamily = "Sans";
    titleStyle.weight = FontWeight::Medium;
    titleStyle.color = CurrentTheme.textPrimary;
    Fonts.drawText(cr, "Dosya Yöneticisi", 15, 8, titleStyle);

    // Path bar
    Renderer::fillRect(cr, {0, 32, (double)w, 35}, CurrentTheme.panelBg);

    TextStyle pathStyle;
    pathStyle.fontSize = 13;
    pathStyle.fontFamily = "Sans";
    pathStyle.color = CurrentTheme.textSecondary;
    Fonts.drawText(cr, currentPath, 15, 42, pathStyle);

    // Back button
    if (currentPath != "/") {
      Rect backBtn = {(double)w - 80, 38, 70, 25};
      bool hover = backBtn.contains(Input::mouseX(), Input::mouseY());

      Renderer::fillRoundedRect(cr, backBtn, 4,
                                hover ? CurrentTheme.surfaceHover
                                      : CurrentTheme.surface);

      TextStyle btnStyle;
      btnStyle.fontSize = 12;
      btnStyle.fontFamily = "Sans";
      btnStyle.color = CurrentTheme.textPrimary;
      btnStyle.align = TextAlign::Center;
      btnStyle.valign = TextVAlign::Middle;
      Fonts.drawTextInRect(cr, "< Geri", backBtn, btnStyle);

      if (hover && Input::mousePressed(MouseButton::Left)) {
        size_t pos = currentPath.find_last_of('/');
        if (pos == 0)
          currentPath = "/";
        else
          currentPath = currentPath.substr(0, pos);
        files = getDirectoryContents(currentPath);
        refreshList();
      }
    }

    listView->draw(cr);

    int mx, my;
    SDL_GetMouseState(&mx, &my);
    drawCursor(cr, mx, my);

    window.endFrame();
    Input::endFrame();
  }

  return 0;
}
