import javax.microedition.lcdui.Canvas;
import javax.microedition.lcdui.Display;
import javax.microedition.lcdui.Graphics;
import javax.microedition.midlet.MIDlet;

/**
 * The game-loop shape most MIDlets use (Asphalt included): startApp() sets
 * the screen and queues a Thread, run() draws, sleeps and repeats. Once the
 * thread runs, the launcher's pump never regains control, so the sleep/yield
 * calls are the only place keys, painting and pacing can be serviced.
 *
 * The test drives the loop through that hook: it stops the loop (static
 * `stop`), counts the frames the thread drew and the key it delivered.
 */
public class YieldMidlet extends MIDlet implements Runnable {
    static int frames;
    static int keyHits;
    static boolean stop;

    private Screen screen;

    public void startApp() {
        screen = new Screen();
        Display.getDisplay(this).setCurrent(screen);
        new Thread(this).start();
    }

    public void pauseApp() { }
    public void destroyApp(boolean u) { }

    public void run() {
        while (!stop) {
            frames++;
            screen.dirty = true;
            screen.repaint();
            nap(20);                     /* launcher services one tick */
            Thread.yield();
        }
        notifyDestroyed();
    }

    private static void nap(long ms) {
        try {
            Thread.sleep(ms);
        } catch (InterruptedException e) {
        }
    }

    static class Screen extends Canvas {
        boolean dirty;

        protected void paint(Graphics g) {
            g.setColor(0xffffff);
            g.fillRect(0, 0, 128, 64);
            g.setColor(0x000000);
            if (dirty)
                g.fillRect(4, 4, 8, 8);   /* frame painted by the thread */
            else
                g.fillRect(100, 50, 4, 4);/* first frame: painted by the pump */
        }

        /* A switch keeps the method's instruction stream varied: the runtime
         * compacts this class's constant pool and rewrites every operand in
         * it, and a mismeasured switch desynchronizes that walk. */
        protected void keyPressed(int k) {
            switch (k) {
            case 1:
                keyHits += 10;
                break;
            case 2:
                keyHits += 100;
                break;
            default:
                keyHits++;
                break;
            }
        }
    }
}
