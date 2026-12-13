package java.io;

public abstract class InputStream {
    public abstract int read() throws IOException;
    public int read(byte[] b, int off, int len) throws IOException {
        for (int i = 0; i < len; i++) {
            int c = read();
            if (c < 0) return i == 0 ? -1 : i;
            b[off + i] = (byte)c;
        }
        return len;
    }
    public int read(byte[] b) throws IOException {
        return read(b, 0, b.length);
    }
    public long skip(long n) throws IOException {
        long done = 0;
        while (done < n) {
            if (read() < 0)
                break;
            done++;
        }
        return done;
    }
    public int available() throws IOException { return 0; }
    public void close() throws IOException { }
}
