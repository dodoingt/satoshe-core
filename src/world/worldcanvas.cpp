#include "world/worldcanvas.h"

#include <cstdio>
#include <cstring>

WorldCanvas::WorldCanvas() : cells(WIDTH * HEIGHT, 0)
{
}

unsigned char WorldCanvas::get(unsigned int x, unsigned int y) const
{
    if (x >= WIDTH || y >= HEIGHT)
        return 0;
    return cells[y * WIDTH + x];
}

void WorldCanvas::set(unsigned int x, unsigned int y, unsigned char color)
{
    if (x >= WIDTH || y >= HEIGHT)
        return;
    if (color < 16)
        cells[y * WIDTH + x] = color;
}

bool WorldCanvas::load(const std::string &filename)
{
    FILE *file = std::fopen(filename.c_str(), "rb");
    if (!file)
        return false;

    char magic[8];
    std::memset(magic, 0, sizeof(magic));
    if (std::fread(magic, 1, 8, file) != 8 ||
        std::memcmp(magic, "SATWORLD", 8) != 0) {
        std::fclose(file);
        return false;
    }

    unsigned char version = 0;
    if (std::fread(&version, 1, 1, file) != 1 || version != 1) {
        std::fclose(file);
        return false;
    }

    std::vector<unsigned char> loaded(WIDTH * HEIGHT, 0);
    size_t read = std::fread(&loaded[0], 1, loaded.size(), file);
    std::fclose(file);
    if (read != loaded.size())
        return false;

    for (unsigned int i = 0; i < loaded.size(); ++i) {
        if (loaded[i] >= 16)
            loaded[i] = 0;
    }
    cells.swap(loaded);
    return true;
}

bool WorldCanvas::save(const std::string &filename) const
{
    FILE *file = std::fopen(filename.c_str(), "wb");
    if (!file)
        return false;

    const char magic[8] = {'S', 'A', 'T', 'W', 'O', 'R', 'L', 'D'};
    const unsigned char version = 1;
    bool ok = std::fwrite(magic, 1, 8, file) == 8;
    if (ok)
        ok = std::fwrite(&version, 1, 1, file) == 1;
    if (ok)
        ok = std::fwrite(&cells[0], 1, cells.size(), file) == cells.size();
    std::fclose(file);
    return ok;
}
