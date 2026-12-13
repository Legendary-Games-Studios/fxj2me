package javax.microedition.rms;

/**
 * Record store. Records are held in RAM for the run: the stock OS build has no
 * Java-visible storage API yet, so a MIDlet that saves progress keeps it until
 * it exits. The API surface is the subset Asphalt uses.
 */
public class RecordStore {
    private static RecordStore[] open = new RecordStore[0];

    private String name;
    private byte[][] records = new byte[4][];
    private int nrecords;

    private RecordStore(String name) {
        this.name = name;
    }

    public static synchronized RecordStore openRecordStore(String name,
                                                           boolean create) {
        for (int i = 0; i < open.length; i++)
            if (open[i].name.equals(name))
                return open[i];
        if (!create)
            return null;
        RecordStore rs = new RecordStore(name);
        RecordStore[] bigger = new RecordStore[open.length + 1];
        System.arraycopy(open, 0, bigger, 0, open.length);
        bigger[open.length] = rs;
        open = bigger;
        return rs;
    }

    public int addRecord(byte[] data, int offset, int numBytes) {
        if (nrecords == records.length) {
            byte[][] bigger = new byte[records.length * 2][];
            System.arraycopy(records, 0, bigger, 0, nrecords);
            records = bigger;
        }
        byte[] r = new byte[numBytes];
        if (numBytes > 0)
            System.arraycopy(data, offset, r, 0, numBytes);
        records[nrecords] = r;
        return ++nrecords;
    }

    public void setRecord(int recordId, byte[] data, int offset, int numBytes) {
        if (recordId < 1 || recordId > nrecords)
            throw new IllegalArgumentException("record id");
        byte[] r = new byte[numBytes];
        if (numBytes > 0)
            System.arraycopy(data, offset, r, 0, numBytes);
        records[recordId - 1] = r;
    }

    public int getRecord(int recordId, byte[] buffer, int offset) {
        if (recordId < 1 || recordId > nrecords)
            throw new IllegalArgumentException("record id");
        byte[] r = records[recordId - 1];
        System.arraycopy(r, 0, buffer, offset, r.length);
        return r.length;
    }

    public int getNumRecords() { return nrecords; }

    public synchronized void closeRecordStore() {
        int j = 0;
        RecordStore[] rest = new RecordStore[open.length > 0 ? open.length - 1 : 0];
        for (int i = 0; i < open.length; i++)
            if (open[i] != this)
                rest[j++] = open[i];
        open = rest;
    }
}
