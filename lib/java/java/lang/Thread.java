package java.lang;

/**
 * CLDC Thread. fxj2me runs one interpreter thread: start() queues the runnable
 * and the MIDP pump runs it (see Thread.__poll). There is no preemption, so a
 * run() that never returns owns the interpreter — but sleep()/yield() are the
 * cooperative yield points: they hand the calculator back to the launcher for
 * one tick (keypad, pending paint, frame pacing), which is what lets a
 * game loop stay interactive. A loop that never sleeps or yields still hangs.
 */
public class Thread implements Runnable {
    private Runnable target;
    private String name;

    private static Runnable[] pending = new Runnable[4];
    private static int npending;
    private static final Thread mainThread = new Thread("main");

    public Thread() { }
    public Thread(Runnable target) { this.target = target; }
    public Thread(String name) { this.name = name; }
    public Thread(Runnable target, String name) {
        this.target = target;
        this.name = name;
    }

    public void run() {
        if (target != null)
            target.run();
    }

    public synchronized void start() {
        if (npending == pending.length) {
            Runnable[] bigger = new Runnable[pending.length * 2];
            System.arraycopy(pending, 0, bigger, 0, npending);
            pending = bigger;
        }
        pending[npending++] = this;
    }

    /* Pump hook: run one queued thread. */
    public static void __poll() {
        Runnable r;
        if (npending == 0)
            return;
        r = pending[0];
        for (int i = 1; i < npending; i++)
            pending[i - 1] = pending[i];
        pending[--npending] = null;
        r.run();
    }

    /* Native: the launcher services one system tick (keys, paint, pacing).
     * It never actually throws, but CLDC declares InterruptedException and
     * MIDlets catch it. */
    public static native void sleep(long millis) throws InterruptedException;
    public static native void yield();

    public static Thread currentThread() { return mainThread; }

    public final String getName() { return name != null ? name : "main"; }
    public final void setName(String name) { this.name = name; }
    public final boolean isAlive() { return false; }
    public final void join() throws InterruptedException { }
}
