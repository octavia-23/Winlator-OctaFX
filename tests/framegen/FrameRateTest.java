package com.winlator.cmod.widget;

public class FrameRateTest {
    public static void main(String[] args) {
        long sec = 1_000_000_000L;
        long[] late = {30,0,30,60000000,30,0,0,30};
        assert FrameRateText.format(sec,1,late).equals("30 in / 30 out [GPU 0 FG 2.0ms 30 skip]");
        assert FrameRateText.format(sec,2,new long[]{30,30,30,30000000,30,30,0,30})
                .equals("30 in / 60 out [CPU 30 FG 1.0ms]");
        assert FrameRateText.format(sec/2,0,new long[]{14,0,0,0,0,0,1,15}).equals("30 in / 28 out");
        assert FrameRateText.format(sec,1,new long[]{-1,-1,0,0,0,0,0,30}).equals("30 in / -- out [GPU -- FG]");
        assert FrameRateText.format(sec,1,null).equals("-- in / -- out");
        assert FrameRateText.format(sec,1,new long[]{28,12,28,28000000,19,15,2,30})
                .equals("30 in / 40 out [GPU 12 FG 1.0ms 15 skip]");
        assert FrameRateText.format(sec,0,new long[8]).equals("0 in / 0 out");
        System.out.println("PASS HUD rates, dropped frames, absent stats, idle, mixed and full generation");
    }
}
