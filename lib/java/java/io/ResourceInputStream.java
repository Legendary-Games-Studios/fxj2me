package java.io;

/* A resource from the MIDlet suite's storage, read as a stream. The bytes stay
 * in flash: only the window a read() call touches is in RAM, so a 20 KB sound
 * or image table can be read on a heap that could never hold it as a byte[].
 * The native side keeps a small buffered handle; open() returns null when the
 * suite does not contain the resource. */
public class ResourceInputStream extends InputStream {
    private int h;                      /* native handle, 0 once closed */

    private ResourceInputStream(int h) {
        this.h = h;
    }

    public static ResourceInputStream open(String name) {
        int h = nOpen(name);
        return h == 0 ? null : new ResourceInputStream(h);
    }

    public int read() {
        return nRead1(h);
    }

    public int read(byte[] b, int off, int len) {
        if (b == null || off < 0 || len < 0 || off + len > b.length)
            return 0;
        if (len == 0)
            return 0;
        return nRead(h, b, off, len);
    }

    public long skip(long n) {
        return nSkip(h, n);
    }

    public int available() {
        return nAvailable(h);
    }

    public void close() {
        nClose(h);
        h = 0;
    }

    private static native int nOpen(String name);
    private static native int nRead1(int h);
    private static native int nRead(int h, byte[] b, int off, int len);
    private static native long nSkip(int h, long n);
    private static native int nAvailable(int h);
    private static native void nClose(int h);
}
