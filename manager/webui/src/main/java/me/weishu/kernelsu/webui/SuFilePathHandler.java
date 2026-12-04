package me.weishu.kernelsu.webui;

import android.util.Log;
import android.webkit.WebResourceResponse;

import androidx.annotation.NonNull;
import androidx.annotation.Nullable;
import androidx.annotation.WorkerThread;
import androidx.webkit.WebViewAssetLoader;

import com.topjohnwu.superuser.Shell;
import com.topjohnwu.superuser.io.SuFile;
import com.topjohnwu.superuser.io.SuFileInputStream;

import java.io.ByteArrayInputStream;
import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.util.zip.GZIPInputStream;

/**
 * {@link WebViewAssetLoader.PathHandler} implementation that serves WebUI module assets
 * from a root-accessible directory via {@code libsu}, plus optional virtual {@code internal/*}
 * resources ({@code internal/insets.css}, {@code internal/colors.css}).
 */
public final class SuFilePathHandler implements WebViewAssetLoader.PathHandler {
    /**
     * Default value to be used as MIME type if guessing MIME type failed.
     */
    public static final String DEFAULT_MIME_TYPE = "text/plain";
    private static final String TAG = "SuFilePathHandler";

    /**
     * Forbidden directories that cannot be exposed by this handler.
     */
    private static final String[] FORBIDDEN_DATA_DIRS =
            new String[]{"/data/data", "/data/system"};

    @NonNull
    private final File mDirectory;
    @NonNull
    private final Shell mShell;
    @Nullable
    private final InsetsSupplier mInsetsSupplier;
    @Nullable
    private final OnInsetsRequestedListener mOnInsetsRequestedListener;
    @Nullable
    private final ColorsCssProvider mColorsCssProvider;

    /**
     * Creates a minimal {@link SuFilePathHandler} serving only files from {@code directory},
     * with insets and Monet colors disabled.
     */
    public SuFilePathHandler(@NonNull File directory, @NonNull Shell rootShell) {
        this(directory, rootShell, null, null, null);
    }

    /**
     * Creates a {@link SuFilePathHandler} with optional insets and Monet CSS providers.
     * Any optional provider may be {@code null} to disable that virtual resource.
     *
     * @param directory                 the exposed module webroot directory.
     * @param rootShell                 {@link Shell} instance with root access to read files.
     * @param insetsSupplier            optional supplier for {@code internal/insets.css}; when
     *                                  {@code null} or returning {@code null}, insets are disabled.
     * @param onInsetsRequestedListener optional callback invoked when {@code internal/insets.css}
     *                                  is requested while insets are enabled.
     * @param colorsCssProvider         optional provider for {@code internal/colors.css}; when
     *                                  {@code null} or returning {@code null}/empty, empty CSS is served.
     * @throws IllegalArgumentException if {@code directory} is forbidden or cannot be canonicalized.
     */
    public SuFilePathHandler(
            @NonNull File directory,
            @NonNull Shell rootShell,
            @Nullable InsetsSupplier insetsSupplier,
            @Nullable OnInsetsRequestedListener onInsetsRequestedListener,
            @Nullable ColorsCssProvider colorsCssProvider
    ) {
        try {
            mDirectory = new File(getCanonicalDirPath(directory));
            if (!isAllowedInternalStorageDir()) {
                throw new IllegalArgumentException("The given directory \"" + directory
                        + "\" is not an allowed WebUI directory");
            }
            mShell = rootShell;
            mInsetsSupplier = insetsSupplier;
            mOnInsetsRequestedListener = onInsetsRequestedListener;
            mColorsCssProvider = colorsCssProvider;
        } catch (IOException e) {
            throw new IllegalArgumentException(
                    "Failed to resolve the canonical path for the given directory: "
                            + directory.getPath(), e);
        }
    }

    public static String getCanonicalDirPath(@NonNull File file) throws IOException {
        String canonicalPath = file.getCanonicalPath();
        if (!canonicalPath.endsWith("/")) canonicalPath += "/";
        return canonicalPath;
    }

    @Nullable
    public static File getCanonicalFileIfChild(@NonNull File parent, @NonNull String child)
            throws IOException {
        String parentCanonicalPath = getCanonicalDirPath(parent);
        String childCanonicalPath = new File(parent, child).getCanonicalPath();
        if (childCanonicalPath.startsWith(parentCanonicalPath)) {
            return new File(childCanonicalPath);
        }
        return null;
    }

    @NonNull
    private static InputStream handleSvgzStream(@NonNull String path,
                                                @NonNull InputStream stream) throws IOException {
        return path.endsWith(".svgz") ? new GZIPInputStream(stream) : stream;
    }

    public static InputStream openFile(@NonNull File file, @NonNull Shell shell) throws IOException {
        SuFile suFile = new SuFile(file.getAbsolutePath());
        suFile.setShell(shell);
        InputStream fis = SuFileInputStream.open(suFile);
        return handleSvgzStream(file.getPath(), fis);
    }

    /**
     * Use {@link MimeUtil#getMimeFromFileName} to guess MIME type or return
     * {@link #DEFAULT_MIME_TYPE} if it cannot be determined.
     */
    @NonNull
    public static String guessMimeType(@NonNull String filePath) {
        String mimeType = MimeUtil.getMimeFromFileName(filePath);
        return mimeType == null ? DEFAULT_MIME_TYPE : mimeType;
    }

    private boolean isAllowedInternalStorageDir() throws IOException {
        String dir = getCanonicalDirPath(mDirectory);

        for (String forbiddenPath : FORBIDDEN_DATA_DIRS) {
            if (dir.startsWith(forbiddenPath)) {
                return false;
            }
        }
        return true;
    }

    @Override
    @WorkerThread
    @NonNull
    public WebResourceResponse handle(@NonNull String path) {
        if ("internal/insets.css".equals(path)) {
            String css = "";
            if (mInsetsSupplier != null) {
                Insets insets = mInsetsSupplier.get();
                if (insets != null) {
                    if (mOnInsetsRequestedListener != null) {
                        mOnInsetsRequestedListener.onInsetsRequested(true);
                    }
                    css = insets.getCss();
                }
            }
            return new WebResourceResponse(
                    "text/css",
                    "utf-8",
                    new ByteArrayInputStream(css.getBytes(StandardCharsets.UTF_8))
            );
        }
        if ("internal/colors.css".equals(path)) {
            String css = mColorsCssProvider != null ? mColorsCssProvider.getColorsCss() : "";
            if (css == null) {
                css = "";
            }
            return new WebResourceResponse(
                    "text/css",
                    "utf-8",
                    new ByteArrayInputStream(css.getBytes(StandardCharsets.UTF_8))
            );
        }
        try {
            File file = getCanonicalFileIfChild(mDirectory, path);
            if (file != null) {
                InputStream is = openFile(file, mShell);
                String mimeType = guessMimeType(path);
                return new WebResourceResponse(mimeType, null, is);
            } else {
                Log.e(TAG, String.format(
                        "The requested file: %s is outside the mounted directory: %s", path,
                        mDirectory));
            }
        } catch (IOException e) {
            Log.e(TAG, "Error opening the requested path: " + path, e);
        }
        return new WebResourceResponse(null, null, null);
    }

    public interface InsetsSupplier {
        @Nullable
        Insets get();
    }

    public interface OnInsetsRequestedListener {
        void onInsetsRequested(boolean enable);
    }

    public interface ColorsCssProvider {
        @Nullable
        String getColorsCss();
    }
}
