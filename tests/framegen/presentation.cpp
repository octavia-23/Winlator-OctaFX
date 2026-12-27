#include <atomic>
#include <cassert>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <vector>
struct pollfd {int fd; short events, revents;};
enum { POLLIN = 1, POLLERR = 2, POLLNVAL = 4 };
int state[140], closed[140];
int poll(pollfd *p, int count, int timeout) {
    assert(count==1 && timeout==0);
    p->revents=state[p->fd];
    if (p->revents==-1) {errno=EINTR;return -1;}
    return p->revents!=0;
}
int close(int fd) {assert(!closed[fd]++);return 0;}
#include "stats.inc"
int main() {
    {
        PresentationStats s(42);
        s.recordGeneration(false,false,100);
        s.recordGeneration(true,false,200);
        s.recordGeneration(true,true,300);
        state[0]=POLLIN;
        state[1]=-1;
        s.completed(0,false);
        s.completed(1,true);
        auto first=s.drain();
        assert(first.available && first.native==1 && !first.synthetic);
        assert(first.attempts==3 && first.generated==2 && first.submitted==1 && first.generationNs==600);
        state[1]=POLLIN;
        auto next=s.drain();
        assert(!next.native && next.synthetic==1 && !next.attempts && !next.generationNs);
        assert(!s.drain().synthetic);
        s.completed(-1,false);
        assert(!s.drain().available);
        state[2]=POLLERR;
        s.completed(2,false);
        assert(!s.drain().available);
        for (int i=3;i<132;i++) s.completed(i,true);
        assert(!s.drain().available && closed[131]);
    }
    for (int i=0;i<132;i++) assert(closed[i]==1);
    puts("PASS presentation accounting, delayed, interrupted, missing and failed fences, overflow and FD cleanup");
}
