#!/bin/bash
# LumanovOS Desktop - Build Script
# SDL2 + Cairo + Pango based desktop environment

set -e

echo "🔨 LumanovOS Desktop Building..."
echo "================================"

# Colors
RED='\033[0;31m'
GREEN='\033[0;32m'
YELLOW='\033[1;33m'
NC='\033[0m' # No Color

# Check for dependencies
check_deps() {
    echo -e "${YELLOW}Checking dependencies...${NC}"
    
    deps=(
        "libsdl2-dev"
        "libsdl2-image-dev"
        "libcairo2-dev"
        "libpango1.0-dev"
        "librsvg2-dev"
        "libfontconfig1-dev"
        "cmake"
        "build-essential"
    )
    
    missing=""
    for dep in "${deps[@]}"; do
        if ! dpkg -l | grep -q "ii  $dep"; then
            missing="$missing $dep"
        fi
    done
    
    if [ -n "$missing" ]; then
        echo -e "${YELLOW}Missing packages:$missing${NC}"
        echo "Installing..."
        sudo apt update
        sudo apt install -y $missing
    else
        echo -e "${GREEN}All dependencies installed.${NC}"
    fi
}

# Build with CMake
build_cmake() {
    echo -e "${YELLOW}Building with CMake...${NC}"
    
    mkdir -p build
    cd build
    
    cmake .. -DCMAKE_BUILD_TYPE=Release
    make -j$(nproc)
    
    cd ..
    
    echo -e "${GREEN}Build complete!${NC}"
}

# Alternative: Direct compilation (if CMake fails)
build_direct() {
    echo -e "${YELLOW}Building directly with g++...${NC}"
    
    mkdir -p bin/apps
    
    # Compiler flags
    CFLAGS="-O2 -Wall -std=c++17"
    PKGFLAGS=$(pkg-config --cflags --libs sdl2 SDL2_image cairo pangocairo librsvg-2.0 fontconfig)
    
    # Compile library objects
    echo "Compiling core libraries..."
    g++ $CFLAGS -c libs/core/window.cpp -o libs/core/window.o $PKGFLAGS
    g++ $CFLAGS -c libs/core/event.cpp -o libs/core/event.o $PKGFLAGS
    g++ $CFLAGS -c libs/core/renderer.cpp -o libs/core/renderer.o $PKGFLAGS
    
    echo "Compiling graphics libraries..."
    g++ $CFLAGS -c libs/graphics/cairo_utils.cpp -o libs/graphics/cairo_utils.o $PKGFLAGS
    g++ $CFLAGS -c libs/graphics/colors.cpp -o libs/graphics/colors.o $PKGFLAGS
    
    echo "Compiling text libraries..."
    g++ $CFLAGS -c libs/text/font_manager.cpp -o libs/text/font_manager.o $PKGFLAGS
    g++ $CFLAGS -c libs/text/text_layout.cpp -o libs/text/text_layout.o $PKGFLAGS
    
    echo "Compiling animation libraries..."
    g++ $CFLAGS -c libs/animation/tween.cpp -o libs/animation/tween.o $PKGFLAGS
    g++ $CFLAGS -c libs/animation/animator.cpp -o libs/animation/animator.o $PKGFLAGS
    
    echo "Compiling theme library..."
    g++ $CFLAGS -c libs/theme/theme.cpp -o libs/theme/theme.o $PKGFLAGS
    
    echo "Compiling UI widgets..."
    g++ $CFLAGS -c libs/ui/widget.cpp -o libs/ui/widget.o $PKGFLAGS
    g++ $CFLAGS -c libs/ui/button.cpp -o libs/ui/button.o $PKGFLAGS
    g++ $CFLAGS -c libs/ui/label.cpp -o libs/ui/label.o $PKGFLAGS
    g++ $CFLAGS -c libs/ui/panel.cpp -o libs/ui/panel.o $PKGFLAGS
    g++ $CFLAGS -c libs/ui/textbox.cpp -o libs/ui/textbox.o $PKGFLAGS
    g++ $CFLAGS -c libs/ui/slider.cpp -o libs/ui/slider.o $PKGFLAGS
    g++ $CFLAGS -c libs/ui/listview.cpp -o libs/ui/listview.o $PKGFLAGS
    g++ $CFLAGS -c libs/ui/dock.cpp -o libs/ui/dock.o $PKGFLAGS
    
    # Collect all objects
    OBJS="libs/core/*.o libs/graphics/*.o libs/text/*.o libs/animation/*.o libs/theme/*.o libs/ui/*.o"
    
    # Link shell
    echo "Linking lumanovos-shell..."
    g++ $CFLAGS -I. core/shell.cpp $OBJS -o bin/lumanovos-shell $PKGFLAGS
    
    # Link applications
    for app in files settings terminal notepad browser monitor; do
        echo "Linking $app..."
        g++ $CFLAGS -I. apps/$app/main.cpp $OBJS -o bin/apps/$app $PKGFLAGS
    done
    
    echo -e "${GREEN}Build complete!${NC}"
}

# Clean
clean() {
    echo "Cleaning..."
    rm -rf build bin
    find . -name "*.o" -delete
    echo "Done."
}

# Main
case "${1:-build}" in
    deps)
        check_deps
        ;;
    cmake)
        check_deps
        build_cmake
        ;;
    direct)
        check_deps
        build_direct
        ;;
    clean)
        clean
        ;;
    build|*)
        check_deps
        if command -v cmake &> /dev/null; then
            build_cmake
        else
            build_direct
        fi
        ;;
esac

echo ""
echo -e "${GREEN}✅ Build finished!${NC}"
echo ""
echo "Run with:"
echo "  ./bin/lumanovos-shell"
echo ""
echo "Or individual apps:"
echo "  ./bin/apps/files"
echo "  ./bin/apps/settings"
echo "  ./bin/apps/terminal"
echo "  ./bin/apps/notepad"
echo "  ./bin/apps/browser"
echo "  ./bin/apps/monitor"
