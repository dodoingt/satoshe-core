#ifndef SATOSHE_WORLD_WORLDCANVAS_H
#define SATOSHE_WORLD_WORLDCANVAS_H

#include <cstdint>
#include <string>
#include <vector>

class WorldCanvas
{
public:
    static const unsigned int WIDTH = 256;
    static const unsigned int HEIGHT = 256;

    WorldCanvas();

    unsigned char get(unsigned int x, unsigned int y) const;
    void set(unsigned int x, unsigned int y, unsigned char color);
    bool load(const std::string &filename);
    bool save(const std::string &filename) const;

private:
    std::vector<unsigned char> cells;
};

#endif
