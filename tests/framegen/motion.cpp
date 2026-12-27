#include <cstdint>
#include <cstdio>
#include <cassert>
#include <algorithm>
#include <random>

int clip(int x, int a, int b) { return std::max(a, std::min(x, b)); }
constexpr int W = 320, H = 320, stride = 328;
int8_t m_flowX[100], m_flowY[100], m_filteredFlowX[100], m_filteredFlowY[100];
uint8_t a[stride*H*4], b[stride*H*4], c[stride*H*4], la[80*80], lb[80*80];
#include "motion.inc"

int main() {
    std::mt19937 rng(123);
    double worst = 0;
    for (int dx : {0, 8, -8, 16, -16}) for (int dy : {0, 8, -8, 16, -16}) {
        for (auto &p : a) p = rng() % 256;
        std::fill_n(c, sizeof(c), 77);
        for (int y=0; y<H; ++y) for (int x=0; x<W; ++x)
            for (int k=0; k<4; ++k)
                b[(y*stride+x)*4+k] = a[(((y-dy+H)%H)*stride+(x-dx+W)%W)*4+k];
        extractLumaSlice(a,stride,la,80,0,80);
        extractLumaSlice(b,stride,lb,80,0,80);
        computeBlockMotionSlice(la,lb,m_flowX,m_flowY,80,80,0,10);
        filterMotionField(10,10);
        synthesizeFrameSlice(a,stride,b,stride,c,stride,m_filteredFlowX,m_filteredFlowY,W,H,80,80,0,H);
        double error = 0;
        for (int y=0; y<H; ++y) for (int x=0; x<stride; ++x) {
            int i=(y*stride+x)*4;
            if (x>=W) {
                for (int k=0;k<4;k++) assert(c[i+k]==77);
                continue;
            }
            assert(c[i+3]==255);
            if (y<64 || y>=256 || x<64 || x>=256) continue;
            for(int k=0;k<3;k++) error+=std::abs(c[i+k]-a[i+k-(dy*stride+dx)*2]);
        }
        error /= 192*192*3;
        if (!dx && !dy) assert(error == 0);
        worst = std::max(worst,error);
        assert(error < 0.2);
    }
    printf("PASS 25 translation cases, alpha and padded stride. Worst RGB MAE %.4f\n",worst);
}
