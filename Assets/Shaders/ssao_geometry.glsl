ivec2 ssaoFullPixel(ivec2 halfPixel, ivec2 fullSize) {
    return min(halfPixel * 2 + 1, fullSize - 1);
}
