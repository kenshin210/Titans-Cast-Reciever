package android.content;
import android.content.res.AssetFileDescriptor;
import android.net.Uri;
public class ContentResolver {
    public AssetFileDescriptor openAssetFileDescriptor(Uri uri, String mode) { return new AssetFileDescriptor(new java.io.File(uri.path)); }
}
