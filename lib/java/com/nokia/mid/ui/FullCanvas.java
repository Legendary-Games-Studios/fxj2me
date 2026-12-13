package com.nokia.mid.ui;

import javax.microedition.lcdui.Canvas;

/**
 * Nokia UI API full-screen canvas.
 *
 * fxj2me renders every Canvas into the whole 128x64 frame, so full screen is
 * already the normal state; the flag exists because MIDlets query it, and
 * setFullScreenMode() cannot make the display any smaller.
 */
public abstract class FullCanvas extends Canvas {
    public static final int KEY_SOFTKEY1 = -6;
    public static final int KEY_SOFTKEY2 = -7;
    public static final int KEY_SOFTKEY3 = -5;

    private boolean fullScreen = true;

    protected FullCanvas() { }

    protected FullCanvas(boolean fullScreen) { this.fullScreen = fullScreen; }

    public void setFullScreenMode(boolean on) { fullScreen = on; }

    public boolean isFullScreenMode() { return fullScreen; }
}
