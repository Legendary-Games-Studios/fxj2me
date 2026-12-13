package java.io;

/**
 * PrintStream. The stock OS has no console and fxj2me has no debug log, so
 * output is accepted and discarded: a MIDlet that logs must not fail.
 */
public class PrintStream {
    public PrintStream() { }

    public void print(String s) { }
    public void print(int i) { }
    public void print(char c) { }
    public void print(Object o) { }

    public void println() { }
    public void println(String s) { }
    public void println(int i) { }
    public void println(char c) { }
    public void println(Object o) { }

    public void flush() { }
    public void close() { }
}
