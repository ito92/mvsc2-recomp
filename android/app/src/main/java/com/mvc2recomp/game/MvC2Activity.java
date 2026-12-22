package com.mvc2recomp.game;

import android.content.pm.PackageInfo;
import android.content.pm.PackageManager;
import android.content.res.AssetManager;
import android.content.Intent;
import android.net.Uri;
import android.os.Bundle;
import android.os.Build;
import android.os.Environment;
import android.os.storage.StorageManager;
import android.os.storage.StorageVolume;
import android.provider.DocumentsContract;
import android.util.Log;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.ViewGroup;

import org.libsdl.app.SDLActivity;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;

/**
 * Where the game runs from (its home: game/ holds the game files, data/ the settings and saves):
 *  - An APK built without the game (scripts/build-android.sh, the default): a folder the player chooses once with
 *    Android's own folder picker, anywhere, an SD card included, kept outside the app so it outlives a reinstall. The
 *    app needs "All files access" to read and write it with plain file paths (the game's own file code); it asks first.
 *    The folder chosen is the one with default.xbe in it, whatever its name (its parent is the home then, where data/
 *    goes), or one that holds a game folder (game/default.xbe). Remembered.
 *  - An APK built with --embed-game: the app's external files folder (Android/data/com.mvc2recomp.game/files), with
 *    game/ copied out of the APK on the first start of each install.
 * The native side (main.c) asks gameHome() until it has one.
 */
public class MvC2Activity extends SDLActivity {
    private static final String TAG = "MvC2";
    private TouchControls touch;

    /** SDL takes the last entry as the library holding SDL_main. */
    @Override
    protected String[] getLibraries() {
        return new String[] { "SDL2", "main" };
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        sSelf = this;
        addTouchControls();
        addFpsCounter();
        if (hasEmbeddedGame()) stageGameFiles(); else findGameFolder();
    }

    @Override
    protected void onResume() {
        super.onResume();
        if (sHome == null && !hasEmbeddedGame() && mAskingAccess) { mAskingAccess = false; findGameFolder(); }
    }

    // ---- FPS counter: frames presented per second, top-left, on the letterbox bar ----

    /** Total game frames, or -1 when MVC2_FPS=0 asks for no counter (src/main.c). */
    private static native int nativeFlips();
    private static native int nativeRenderedFlips();

    private void addFpsCounter() {
        if (mLayout == null) return;
        final android.widget.TextView fps = new android.widget.TextView(this);
        fps.setTextColor(0xFFFFFFFF);
        fps.setTypeface(android.graphics.Typeface.MONOSPACE, android.graphics.Typeface.BOLD);
        fps.setTextSize(android.util.TypedValue.COMPLEX_UNIT_SP, 14);
        fps.setShadowLayer(3f, 1f, 1f, 0xFF000000);
        final int pad = (int) (getResources().getDisplayMetrics().density * 12);
        fps.setPadding(pad * 2, pad, pad, pad);           /* off the rounded corner */
        mLayout.addView(fps, new ViewGroup.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));
        final android.os.Handler h = new android.os.Handler(android.os.Looper.getMainLooper());
        h.post(new Runnable() {
            long t0; int f0 = -1, r0;
            @Override public void run() {
                int f, r;
                try { f = nativeFlips(); r = nativeRenderedFlips(); }
                catch (UnsatisfiedLinkError e) { f = r = 0; }
                long t = android.os.SystemClock.elapsedRealtime();
                if (f < 0) { fps.setVisibility(android.view.View.GONE); }
                else {
                    if (f0 >= 0 && t > t0) {
                        double seconds = (t - t0) / 1000.0;
                        fps.setText(String.format(java.util.Locale.US, "%.0f FPS | %.0f GAME", (r - r0) / seconds, (f - f0) / seconds));
                    }
                    f0 = f; r0 = r; t0 = t;
                }
                h.postDelayed(this, 1000);
            }
        });
    }

    /** Full screen: the system bars stay hidden (a swipe from the edge shows them for a moment). */
    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        if (hasFocus) hideSystemBars();
    }

    @SuppressWarnings("deprecation")
    private void hideSystemBars() {
        getWindow().getDecorView().setSystemUiVisibility(
                android.view.View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY
                | android.view.View.SYSTEM_UI_FLAG_FULLSCREEN
                | android.view.View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
                | android.view.View.SYSTEM_UI_FLAG_LAYOUT_STABLE
                | android.view.View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION
                | android.view.View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN);
    }

    /** SDL keeps native state that a relaunch in the same process would find already initialized. */
    @Override
    protected void onDestroy() {
        super.onDestroy();
        if (isFinishing()) System.exit(0);
    }

    // ---- Touch controls: phones and tablets; TVs (no touchscreen) get none ----

    private void addTouchControls() {
        if (mLayout == null || !getPackageManager().hasSystemFeature(PackageManager.FEATURE_TOUCHSCREEN)) return;
        touch = new TouchControls(this);
        mLayout.addView(touch, new ViewGroup.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.MATCH_PARENT));
    }

    private static boolean fromController(int source) {
        return (source & InputDevice.SOURCE_GAMEPAD) == InputDevice.SOURCE_GAMEPAD
                || (source & InputDevice.SOURCE_JOYSTICK) == InputDevice.SOURCE_JOYSTICK;
    }

    /** A real controller hides the touch controls until the screen is touched again. */
    @Override
    public boolean dispatchGenericMotionEvent(MotionEvent event) {
        if (touch != null && fromController(event.getSource())) touch.setActive(false);
        return super.dispatchGenericMotionEvent(event);
    }

    // ---- TV remotes and keyboards ----

    /**
     * A TV remote is a key device, not a gamepad: its centre, Back, Play and Menu buttons would reach the game as keys
     * it does not use (and Back would close the app). They become the game's keyboard controls instead (src/mvc2_keymap.h):
     * centre = A (Z), Back = B (X), Play/Pause = Start (Enter), Menu = Back (Backspace). The D-pad already arrives as
     * the arrow keys, the game's D-pad. Gamepads are left alone: SDL reads them as controllers.
     */
    @Override
    public boolean dispatchKeyEvent(KeyEvent event) {
        final int source = event.getSource();
        if (touch != null && event.getAction() == KeyEvent.ACTION_DOWN && fromController(source)) touch.setActive(false);
        if (!fromController(source)) {
            final int mapped = remoteKey(event.getKeyCode());
            if (mapped != 0) {
                return super.dispatchKeyEvent(new KeyEvent(event.getDownTime(), event.getEventTime(),
                        event.getAction(), mapped, event.getRepeatCount(), 0, event.getDeviceId(),
                        event.getScanCode(), event.getFlags(), source));
            }
        }
        return super.dispatchKeyEvent(event);
    }

    private static int remoteKey(int code) {
        switch (code) {
            case KeyEvent.KEYCODE_DPAD_CENTER:
            case KeyEvent.KEYCODE_BUTTON_SELECT: return KeyEvent.KEYCODE_Z;
            case KeyEvent.KEYCODE_BACK: return KeyEvent.KEYCODE_X;
            case KeyEvent.KEYCODE_MEDIA_PLAY_PAUSE:
            case KeyEvent.KEYCODE_MEDIA_PLAY: return KeyEvent.KEYCODE_ENTER;
            case KeyEvent.KEYCODE_MENU: return KeyEvent.KEYCODE_DEL;
            default: return 0;
        }
    }

    // ---- Game files ----

    /** The game's home folder, null until it is known (read by src/main.c, which waits for it). */
    private static volatile String sHome, sGameDir = "game", sDataDir;
    public static String gameHome() { return sHome; }
    /** The game folder's name in the home (src/main.c, YOUR_GAME_DIR on Android). */
    public static String gameDirName() { return sGameDir; }
    public static String gameDataDir() { return sDataDir; }

    private static MvC2Activity sSelf;
    /** The launcher menu's DEBUG page (src/mvc2_menu_sdl.c): forget the folder, so the next start asks for it. */
    public static void forgetGameFolder() {
        MvC2Activity a = sSelf;
        if (a != null) a.getSharedPreferences(PREFS, MODE_PRIVATE).edit()
                .remove(PREF_GAME).remove(PREF_TREE).remove("game_home").apply();
        Log.i(TAG, "game folder forgotten: the next start asks for it");
    }

    private static final int REQ_TREE = 7101, REQ_PERM = 7102;
    private static final String PREFS = "mvc2", PREF_GAME = "game_folder", PREF_TREE = "game_tree";
    private boolean mAskingAccess;

    private boolean hasEmbeddedGame() {
        try {
            String[] a = getAssets().list("game");
            return a != null && a.length > 0;
        } catch (IOException e) {
            return false;
        }
    }

    private File appHome() {
        File home = getExternalFilesDir(null);
        return home != null ? home : getFilesDir();
    }

    private boolean hasFileAccess() {
        if (android.os.Build.VERSION.SDK_INT >= 30) return android.os.Environment.isExternalStorageManager();
        if (android.os.Build.VERSION.SDK_INT < 23) return true;   /* granted at install */
        return checkSelfPermission(android.Manifest.permission.WRITE_EXTERNAL_STORAGE) == PackageManager.PERMISSION_GRANTED;
    }

    private static boolean isGame(File dir) {
        return dir != null && dir.getParentFile() != null && new File(dir, "default.xbe").isFile();
    }

    /** The remembered folder, or ask: first for file access, then for the folder. */
    private void findGameFolder() {
        if (!hasFileAccess()) {
            dialog("Game files",
                    "MvC2 Recomp plays the game from a folder you choose (an SD card works), so it needs \"All files"
                    + " access\". Allow it on the next screen, then come back.",
                    "Continue", () -> {
                        mAskingAccess = true;
                        if (android.os.Build.VERSION.SDK_INT >= 30) {
                            try {
                                startActivity(new android.content.Intent(
                                        android.provider.Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION,
                                        android.net.Uri.parse("package:" + getPackageName())));
                            } catch (Exception e) {
                                startActivity(new android.content.Intent(
                                        android.provider.Settings.ACTION_MANAGE_ALL_FILES_ACCESS_PERMISSION));
                            }
                        } else {
                            requestPermissions(new String[] { android.Manifest.permission.READ_EXTERNAL_STORAGE,
                                    android.Manifest.permission.WRITE_EXTERNAL_STORAGE }, REQ_PERM);
                        }
                    });
            return;
        }
        android.content.SharedPreferences prefs = getSharedPreferences(PREFS, MODE_PRIVATE);
        String saved = prefs.getString(PREF_GAME, null);
        if (saved == null && prefs.getString("game_home", null) != null)     /* the first builds kept the home */
            saved = new File(prefs.getString("game_home", null), "game").getPath();
        if (saved != null && isGame(new File(saved))) {
            File game = new File(saved);
            String tree = prefs.getString(PREF_TREE, null);
            // Older installations remembered only the path. Obtain a tree grant if the SD card needs repair.
            File media = new File(game, "media");
            File sounds = new File(media, "sounds");
            if (tree == null) ensureSounds(game, null);
            if (tree == null && media.isDirectory() && !sounds.isDirectory()
                    && (!sounds.exists() || (sounds.isFile() && sounds.length() == 0))) {
                askForFolder("Choose your game folder again to allow Android to prepare it.");
            } else {
                useGame(game, tree == null ? null : Uri.parse(tree));
            }
            return;
        }
        askForFolder(saved != null ? "The game folder chosen before (" + saved + ") is not there any more (an SD card"
                + " taken out?). Choose it again." : null);
    }

    @Override
    public void onRequestPermissionsResult(int code, String[] perms, int[] results) {
        super.onRequestPermissionsResult(code, perms, results);
        if (code == REQ_PERM) { mAskingAccess = false; findGameFolder(); }
    }

    private void askForFolder(String why) {
        dialog("Choose the game folder", (why != null ? why + "\n\n" : "")
                        + "Pick the folder with the game's default.xbe in it. Settings and saves are kept beside that"
                        + " folder, in data, or in the app's storage if Android restricts writes to the card.",
                "Choose", () -> {
                    Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE);
                    i.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_GRANT_WRITE_URI_PERMISSION
                            | Intent.FLAG_GRANT_PERSISTABLE_URI_PERMISSION | Intent.FLAG_GRANT_PREFIX_URI_PERMISSION);
                    try {
                        startActivityForResult(i, REQ_TREE);
                    } catch (Exception e) {
                        dialog("No folder picker", "This device has no folder picker.", "Close", this::finish);
                    }
                });
    }

    @Override
    protected void onActivityResult(int code, int result, android.content.Intent data) {
        super.onActivityResult(code, result, data);
        if (code != REQ_TREE) return;
        if (result != RESULT_OK || data == null || data.getData() == null) { askForFolder("No folder was chosen."); return; }
        File dir = treeToFile(data.getData()), game = null;
        if (isGame(dir)) game = dir;
        else if (dir != null && isGame(new File(dir, "game"))) game = new File(dir, "game");
        if (game == null) {
            askForFolder("There is no default.xbe in " + (dir != null ? dir.getPath() : data.getData().toString()) + ".");
            return;
        }
        Uri tree = data.getData();
        int flags = data.getFlags() & (Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_GRANT_WRITE_URI_PERMISSION);
        try {
            getContentResolver().takePersistableUriPermission(tree, flags);
        } catch (SecurityException e) {
            Log.w(TAG, "Could not retain folder permission", e);
        }
        getSharedPreferences(PREFS, MODE_PRIVATE).edit().putString(PREF_GAME, game.getPath())
                .putString(PREF_TREE, tree.toString()).apply();
        useGame(game, tree);
    }

    /** Resolve the selected volume by its UUID. Older devices mount SD cards under names like /storage/sdcard1. */
    private File volumeRoot(String id) {
        if (id.equalsIgnoreCase("primary")) return Environment.getExternalStorageDirectory();
        StorageManager storage = (StorageManager) getSystemService(STORAGE_SERVICE);
        if (storage == null) return null;
        if (Build.VERSION.SDK_INT >= 30) {
            for (StorageVolume volume : storage.getStorageVolumes()) {
                if (id.equalsIgnoreCase(volume.getUuid())) return volume.getDirectory();
            }
        } else if (Build.VERSION.SDK_INT >= 24) {
            // On these releases StorageVolume has a public UUID but no public mount path.
            // External files directories identify the actual mounted volumes by path.
            String suffix = "/Android/data/" + getPackageName() + "/files";
            for (File files : getExternalFilesDirs(null)) {
                if (files == null) continue;
                StorageVolume volume = storage.getStorageVolume(files);
                String path = files.getAbsolutePath();
                if (volume != null && id.equalsIgnoreCase(volume.getUuid()) && path.endsWith(suffix))
                    return new File(path.substring(0, path.length() - suffix.length()));
            }
        } else {
            // Android 5/6 have no public API for enumerating the volume UUID and mount path.
            try {
                Object[] volumes = (Object[]) StorageManager.class.getMethod("getVolumeList").invoke(storage);
                for (Object volume : volumes) {
                    String uuid = (String) volume.getClass().getMethod("getUuid").invoke(volume);
                    if (id.equalsIgnoreCase(uuid))
                        return new File((String) volume.getClass().getMethod("getPath").invoke(volume));
                }
            } catch (Exception e) {
                Log.w(TAG, "Unable to resolve legacy storage volume " + id, e);
            }
        }
        // UUID mount paths are also used directly on many Android devices.
        File conventional = new File("/storage", id);
        return conventional.isDirectory() ? conventional : null;
    }

    /** A folder from the external storage picker as a native filesystem path. */
    private File treeToFile(android.net.Uri tree) {
        if (!"com.android.externalstorage.documents".equals(tree.getAuthority())) return null;
        String id;
        try {
            id = android.provider.DocumentsContract.getTreeDocumentId(tree);
        } catch (Exception e) {
            return null;
        }
        int colon = id.indexOf(':');
        if (colon <= 0) return null;
        String vol = id.substring(0, colon), rel = id.substring(colon + 1);
        File root = volumeRoot(vol);
        if (root == null) return null;
        return rel.isEmpty() ? root : new File(root, rel);
    }

    /** Create the disc's empty sound directory through the picker grant when native writes are restricted. */
    private void ensureSounds(File game, Uri tree) {
        File media = new File(game, "media"), sounds = new File(media, "sounds");
        if (sounds.isDirectory() || !media.isDirectory()) return;
        if (sounds.isFile() && sounds.length() == 0) sounds.delete();
        if (!sounds.exists() && sounds.mkdir()) return;
        // Some older storage drivers report canWrite() even though creating a directory fails.
        if (tree == null) return;
        File selected = treeToFile(tree);
        if (selected == null || !media.getPath().startsWith(selected.getPath() + "/")) return;
        String id = DocumentsContract.getTreeDocumentId(tree);
        String relative = media.getPath().substring(selected.getPath().length() + 1);
        String mediaId = id + (id.endsWith(":") ? "" : "/") + relative;
        try {
            Uri parent = DocumentsContract.buildDocumentUriUsingTree(tree, mediaId);
            if (sounds.isFile() && sounds.length() == 0) {
                Uri empty = DocumentsContract.buildDocumentUriUsingTree(tree, mediaId + "/sounds");
                if (!DocumentsContract.deleteDocument(getContentResolver(), empty)) return;
            }
            if (!sounds.exists()) DocumentsContract.createDocument(getContentResolver(), parent,
                    DocumentsContract.Document.MIME_TYPE_DIR, "sounds");
        } catch (Exception e) {
            Log.w(TAG, "Could not prepare sound directory on selected storage", e);
        }
    }

    private static boolean writableDirectory(File dir) {
        if (!dir.isDirectory() && !dir.mkdirs()) return false;
        try {
            File probe = File.createTempFile(".mvc2-write-", ".tmp", dir);
            probe.delete();
            return true;
        } catch (IOException e) {
            return false;
        }
    }

    /** The settings and saves of an install that carried the game come along the first time a folder is chosen. */
    private void useGame(File game, Uri tree) {
        File home = game.getParentFile(), data = new File(home, "data"), old = new File(appHome(), "data");
        ensureSounds(game, tree);
        boolean hadData = data.isDirectory();
        if (!writableDirectory(data)) {
            Log.i(TAG, "Game storage is read-only to native code; using " + old + " for settings and saves");
            data = old;
            if (!writableDirectory(data)) {
                askForFolder("The app could not create its settings and saves directory. Check available storage.");
                return;
            }
        }
        if (!hadData && !data.equals(old) && old.isDirectory()) {
            try {
                copyDir(old, data);
                File env = new File(appHome(), "env.txt");
                if (env.isFile() && !new File(home, "env.txt").exists()) copyFile(env, new File(home, "env.txt"));
                Log.i(TAG, "settings and saves copied from " + old + " to " + data);
            } catch (IOException e) {
                Log.e(TAG, "copying the old settings failed", e);
            }
        }
        data.mkdirs();
        sDataDir = data.getPath();
        Log.i(TAG, "game home " + home + ", game folder " + game.getName());
        sGameDir = game.getName();
        sHome = home.getPath();
    }

    private static void copyDir(File from, File to) throws IOException {
        File[] kids = from.listFiles();
        to.mkdirs();
        if (kids == null) return;
        for (File k : kids) {
            if (k.isDirectory()) copyDir(k, new File(to, k.getName()));
            else copyFile(k, new File(to, k.getName()));
        }
    }

    private static void copyFile(File from, File to) throws IOException {
        try (InputStream in = new FileInputStream(from); OutputStream out = new FileOutputStream(to)) {
            byte[] buf = new byte[1 << 16];
            int n;
            while ((n = in.read(buf)) > 0) out.write(buf, 0, n);
        }
    }

    private void dialog(String title, String text, String button, Runnable then) {
        new android.app.AlertDialog.Builder(this)
                .setTitle(title).setMessage(text).setCancelable(false)
                .setPositiveButton(button, (d, w) -> then.run())
                .setNegativeButton("Quit", (d, w) -> finish())
                .show();
    }

    private void stageGameFiles() {
        final File home = appHome();
        home.mkdirs();
        new File(home, "data").mkdirs();
        sDataDir = new File(home, "data").getPath();
        PackageInfo info;
        try {
            info = getPackageManager().getPackageInfo(getPackageName(), 0);
        } catch (Exception e) {
            info = null;
        }
        final String stamp = info != null ? Long.toString(info.lastUpdateTime) : "0";
        final File marker = new File(home, ".staged");
        if (stamp.equals(readText(marker))) { sHome = home.getPath(); return; }
        marker.delete();            /* written again once every file is in place; sHome is set then */
        new Thread(() -> {
            long t0 = System.currentTimeMillis();
            try {
                copyTree(getAssets(), "game", home);   /* assets game/game/... -> files/game/... */
                writeText(marker, stamp);
                sHome = home.getPath();
                Log.i(TAG, "game files staged in " + (System.currentTimeMillis() - t0) + " ms");
            } catch (IOException e) {
                Log.e(TAG, "staging game files failed", e);
            }
        }, "MvC2Stage").start();
    }

    private static void copyTree(AssetManager am, String from, File to) throws IOException {
        String[] kids = am.list(from);
        if (kids == null || kids.length == 0) {
            if (to.isDirectory()) return;   /* an empty folder the game made in place of an empty file (media/sounds) */
            to.getParentFile().mkdirs();
            try (InputStream in = am.open(from); OutputStream out = new FileOutputStream(to)) {
                byte[] buf = new byte[1 << 18];
                int n;
                while ((n = in.read(buf)) > 0) out.write(buf, 0, n);
            }
            return;
        }
        to.mkdirs();
        for (String k : kids) copyTree(am, from + "/" + k, new File(to, k));
    }

    private static String readText(File f) {
        try (InputStream in = new FileInputStream(f)) {
            byte[] b = new byte[(int) f.length()];
            int n = in.read(b);
            return new String(b, 0, Math.max(n, 0), "UTF-8").trim();
        } catch (IOException e) {
            return null;
        }
    }

    private static void writeText(File f, String s) throws IOException {
        try (OutputStream out = new FileOutputStream(f)) {
            out.write(s.getBytes("UTF-8"));
        }
    }
}
