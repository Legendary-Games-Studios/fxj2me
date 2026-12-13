package java.lang;

public final class Class<T> {
    private String name;
    private Class() { }
    public String getName() { return name; }
    public String toString() { return "class " + name; }
    public boolean isInstance(Object obj) {
        if (obj == null) return false;
        return isAssignableFrom(obj.getClass());
    }
    public native boolean isAssignableFrom(Class<?> cls);
    public native T newInstance() throws InstantiationException,
        IllegalAccessException;

    /* Resources are served from the installed suite's unpacked entries, or
     * from the MIDlet jar when running from one. They are streamed, not
     * copied into a byte[]: the calculator's heap cannot hold a 20 KB asset. */
    public java.io.InputStream getResourceAsStream(String name) {
        if (name == null)
            return null;
        return java.io.ResourceInputStream.open(name);
    }
}
