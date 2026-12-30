// Exercise scaling with synthetic pixels only. No window or game files needed.
#define SDL_MAIN_HANDLED
#include "map_layer.h"
#include "ui.h"
#include <cstdio>

#define CHECK(expr) do { if (!(expr)) { std::fprintf(stderr, "Failed: %s\n", #expr); return 1; } } while (0)

int main() {
    game::MapLayer map;
    map.Resize(3024, 1964, 200);
    CHECK(map.w == 1512 && map.h == 982);
    CHECK(map.X(3023) == 1511 && map.Y(1963) == 981);
    CHECK(map.ScreenX(100) == 200 && map.ScreenY(50) == 100);

    game::Canvas canvas;
    canvas.physicalW = 3024;
    canvas.physicalH = 1964;
    for (int percent = 100; percent <= 300; percent += 25) {
        game::UiSize ui{302400 / percent, 196400 / percent};
        canvas.w = ui.w;
        canvas.h = ui.h;
        for (int x = 0; x < canvas.physicalW; ++x) {
            const int col = ui.X(x, canvas.physicalW);
            CHECK(canvas.X(col) <= x && x < canvas.X(col + 1));
        }
        for (int y = 0; y < canvas.physicalH; ++y) {
            const int row = ui.Y(y, canvas.physicalH);
            CHECK(canvas.Y(row) <= y && y < canvas.Y(row + 1));
        }
    }

    // Draw into a subrectangle, as on the campaign map. Leave its border alone.
    map.Resize(4, 4, 200);
    map.pixels = {0, 0, 0, 255, 255, 0, 0, 255, 0, 255, 0, 255, 255, 255, 0, 255};
    uint8_t frame[6 * 6 * 4] = {};
    uint8_t* row = frame + (6 + 1) * 4;
    map.Composite(row, 6 * 4, false);
    CHECK(row[4] == 0 && row[8] == 255 && row[12] == 255 && row[16] == 0);
#if SDL_VERSION_ATLEAST(2, 0, 16)
    map.Composite(row, 6 * 4, true);
    CHECK(row[4] > 0 && row[4] < row[8] && row[8] < 255 && row[16] == 0);
#endif
    return 0;
}
