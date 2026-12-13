package java.io;

public class ByteArrayInputStream extends InputStream {
    protected byte[] buf;
    protected int pos;

    public ByteArrayInputStream(byte[] buf) {
        this.buf = buf;
    }

    public int read() {
        return pos < buf.length ? buf[pos++] & 0xff : -1;
    }

    public int read(byte[] b, int off, int len) {
        if (pos >= buf.length)
            return -1;
        int n = buf.length - pos;
        if (n > len)
            n = len;
        System.arraycopy(buf, pos, b, off, n);
        pos += n;
        return n;
    }

    public int available() { return buf.length - pos; }
    public void close() { }
}
