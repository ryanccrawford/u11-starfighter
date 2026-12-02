package com.ryanccrawford.u11starfighter;

import android.app.NativeActivity;
import android.graphics.Rect;
import android.os.Bundle;
import android.view.View;
import android.view.Window;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.view.WindowManager;

/**
 * NativeActivity that runs the game full-screen: immersive (system bars hidden, swipe shows them
 * transiently), drawn under the camera cut-out, screen kept on, and the edge-swipe back gesture
 * excluded along the sides so the touch joystick / fire buttons do not trigger "back".
 */
public class MainActivity extends NativeActivity {
    @Override
    protected void onCreate(Bundle savedInstanceState) {
        Window w = getWindow();
        WindowManager.LayoutParams lp = w.getAttributes();
        lp.layoutInDisplayCutoutMode = WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_ALWAYS;
        w.setAttributes(lp);
        w.setDecorFitsSystemWindows(false);
        w.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        super.onCreate(savedInstanceState);
    }

    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        if (!hasFocus) return;
        WindowInsetsController c = getWindow().getInsetsController();
        if (c != null) {
            c.hide(WindowInsets.Type.systemBars());
            c.setSystemBarsBehavior(WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
        }
        final View decor = getWindow().getDecorView();
        decor.post(new Runnable() {
            @Override
            public void run() {
                // The system caps exclusion at 200 dp of height per edge; centre it on the screen's sides.
                int w = decor.getWidth(), h = decor.getHeight();
                int strip = (int) (40 * decor.getResources().getDisplayMetrics().density);
                int tall = (int) (200 * decor.getResources().getDisplayMetrics().density);
                Rect left = new Rect(0, (h - tall) / 2, strip, (h + tall) / 2);
                Rect right = new Rect(w - strip, (h - tall) / 2, w, (h + tall) / 2);
                java.util.ArrayList<Rect> both = new java.util.ArrayList<Rect>();
                both.add(left);
                both.add(right);
                decor.setSystemGestureExclusionRects(both);
            }
        });
    }
}
