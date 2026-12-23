package android.content.res;
import java.io.*;
public class AssetFileDescriptor implements Closeable {
    private final File f;
    public AssetFileDescriptor(File f) { this.f = f; }
    public long getLength() { return f.length(); }
    public long getStartOffset() { return 0; }
    public FileInputStream createInputStream() throws IOException { return new FileInputStream(f); }
    public void close() {}
}
