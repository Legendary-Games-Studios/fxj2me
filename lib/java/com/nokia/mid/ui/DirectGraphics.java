package com.nokia.mid.ui;

import javax.microedition.lcdui.Graphics;

/**
 * Nokia UI API direct pixel access. The VM's framebuffer is 1 bit per pixel,
 * so every source format is reduced to luminance and dithered exactly like
 * Graphics.drawRGB(); getPixels() reports the rendered frame as black/white.
 */
public class DirectGraphics {
    public static final int TYPE_BYTE_1_GRAY = 1;
    public static final int TYPE_BYTE_1_GRAY_VERTICAL = 2;
    public static final int TYPE_BYTE_2_GRAY = 3;
    public static final int TYPE_BYTE_4_GRAY = 4;
    public static final int TYPE_BYTE_8_GRAY = 5;
    public static final int TYPE_BYTE_332_RGB = 6;
    public static final int TYPE_USHORT_444_RGB = 7;
    public static final int TYPE_USHORT_4444_ARGB = 8;
    public static final int TYPE_USHORT_565_RGB = 9;
    public static final int TYPE_USHORT_555_RGB = 10;
    public static final int TYPE_INT_888_RGB = 11;
    public static final int TYPE_INT_8888_ARGB = 12;

    public static final int FLIP_HORIZONTAL = 0x2000;
    public static final int FLIP_VERTICAL = 0x4000;
    public static final int ROTATE_90 = 0x8000;
    public static final int ROTATE_180 = 0x1000;
    public static final int ROTATE_270 = 0x200;

    private Graphics g;

    DirectGraphics(Graphics g) { this.g = g; }

    public Graphics getGraphics() { return g; }

    public void drawPixels(short[] pixels, boolean transparency, int offset,
                           int scanlength, int x, int y, int width, int height,
                           int manipulation, int format) {
        nDrawPixels(g, pixels, transparency, offset, scanlength, x, y,
                    width, height, manipulation, format);
    }

    public void getPixels(short[] pixels, int offset, int scanlength,
                          int x, int y, int width, int height, int format) {
        nGetPixels(g, pixels, offset, scanlength, x, y, width, height, format);
    }

    public void setARGBColor(int argb) {
        g.setColor((argb >> 16) & 0xff, (argb >> 8) & 0xff, argb & 0xff);
    }

    public int getAlphaComponent() { return 0xff; }

    private static native void nDrawPixels(Graphics g, short[] pixels,
                                           boolean transparency, int offset,
                                           int scanlength, int x, int y,
                                           int width, int height,
                                           int manipulation, int format);

    private static native void nGetPixels(Graphics g, short[] pixels, int offset,
                                          int scanlength, int x, int y,
                                          int width, int height, int format);
}
