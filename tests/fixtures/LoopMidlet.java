import javax.microedition.lcdui.Canvas;
import javax.microedition.lcdui.Display;
import javax.microedition.lcdui.Graphics;
import javax.microedition.midlet.MIDlet;

/**
 * A loop that never ends and never returns to the pump — the state a game
 * enters between frames. Used by test_yield to prove the launcher can still
 * leave: an aborted tick unwinds the MIDlet's own interpreter stack.
 */
public class LoopMidlet extends MIDlet implements Runnable {
    public void startApp() {
        Display.getDisplay(this).setCurrent(new Canvas() {
            protected void paint(Graphics g) { }
        });
        new Thread(this).start();
    }

    public void pauseApp() { }
    public void destroyApp(boolean u) { }

    public void run() {
        while (true) {
            try {
                Thread.sleep(1);
            } catch (InterruptedException e) {
            }
        }
    }
}
