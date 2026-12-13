package com.nokia.mid.ui;

import javax.microedition.lcdui.Graphics;

/** Nokia UI API entry point: wrap a Graphics in a DirectGraphics. */
public class DirectUtils {
    public static DirectGraphics getDirectGraphics(Graphics g) {
        return new DirectGraphics(g);
    }
}
