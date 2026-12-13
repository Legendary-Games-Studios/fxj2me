import javax.microedition.midlet.MIDlet;
import javax.microedition.lcdui.Canvas;
import javax.microedition.lcdui.Display;
import javax.microedition.lcdui.Graphics;
import com.nokia.mid.ui.DirectGraphics;
import com.nokia.mid.ui.DirectUtils;
import com.nokia.mid.ui.FullCanvas;

/** Fixture: a MIDlet canvas built on the Nokia UI API (FullCanvas and
 * DirectGraphics), the classes Asphalt's MIDlet subclasses. */
public class NokiaMidlet extends MIDlet {
    static NokiaCanvas canvas;
    static int resFirst = -1;
    static int resRest = -1;

    public void startApp() {
        try {
            java.io.InputStream in =
                getClass().getResourceAsStream("/res/hello.txt");
            if (in != null) {
                resFirst = in.read();
                int n = 0;
                while (in.read() >= 0)
                    n++;
                resRest = n;
            }
        } catch (java.io.IOException e) {
            resFirst = -2;
        }
        canvas = new NokiaCanvas();
        Display.getDisplay(this).setCurrent(canvas);
    }

    public void pauseApp() { }

    public void destroyApp(boolean unconditional) { }
}

class NokiaCanvas extends FullCanvas {
    static int paints;
    static int darkCount;      /* black pixels read back from the 565 block */
    static int firstIsWhite;
    static int screenMode;     /* setFullScreenMode(false/true) round trip */

    protected void paint(Graphics g) {
        short[] src = new short[8];
        /* Black/white only: mid-tones dither, so their pixels depend on the
         * Bayer cell and would make the test coordinate-fragile. */
        src[0] = 0x0000;
        src[1] = (short)0xFFFF;
        src[2] = 0x0000;
        src[3] = (short)0xFFFF;
        src[4] = 0x0000;
        src[5] = (short)0xFFFF;
        src[6] = 0x0000;
        src[7] = (short)0xFFFF;

        DirectGraphics dg = DirectUtils.getDirectGraphics(g);
        g.setColor(255, 255, 255);
        g.fillRect(0, 0, 128, 64);
        dg.drawPixels(src, false, 0, 4, 10, 10, 4, 2, 0,
                      DirectGraphics.TYPE_USHORT_565_RGB);

        short[] back = new short[8];
        dg.getPixels(back, 0, 4, 10, 10, 4, 2,
                     DirectGraphics.TYPE_USHORT_565_RGB);
        int dark = 0;
        for (int i = 0; i < 8; i++)
            if (back[i] == 0)
                dark++;
        darkCount = dark;
        firstIsWhite = back[0] != 0 ? 1 : 0;

        dg.drawPixels(src, false, 0, 4, 40, 10, 4, 2,
                      DirectGraphics.ROTATE_90,
                      DirectGraphics.TYPE_USHORT_565_RGB);

        setFullScreenMode(false);
        screenMode = isFullScreenMode() ? 0 : 1;
        setFullScreenMode(true);
        paints++;
    }
}
