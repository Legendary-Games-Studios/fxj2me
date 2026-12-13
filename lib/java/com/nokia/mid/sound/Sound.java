package com.nokia.mid.sound;

/**
 * Nokia UI API sound. fxj2me has no audio hardware (see DESIGN.md): the calls
 * are accepted and nothing plays, and the state stays STOPPED so a MIDlet
 * that polls it never waits for a track that cannot finish.
 */
public class Sound {
    public static final int FORMAT_MIDI = 1;
    public static final int FORMAT_TONE = 2;
    public static final int FORMAT_WAV = 5;

    public static final int SOUND_PLAYING = 0;
    public static final int SOUND_STOPPED = 1;
    public static final int SOUND_UNINITIALIZED = 3;

    private int gain = 100;

    public Sound(byte[] data, int type) { }

    public Sound(int frequency, long duration) { }

    public int getState() { return SOUND_STOPPED; }

    public void play(int loop) { }

    public void stop() { }

    public void setGain(int gain) { if (gain >= 0 && gain <= 100) this.gain = gain; }

    public int getGain() { return gain; }

    public void release() { }
}
