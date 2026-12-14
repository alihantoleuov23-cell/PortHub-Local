package dev.porthub.unityrunner;

import android.app.AlertDialog;
import android.content.Context;
import android.content.SharedPreferences;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.RectF;
import android.text.InputType;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;
import android.widget.AdapterView;
import android.widget.ArrayAdapter;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.SeekBar;
import android.widget.Spinner;
import android.widget.TextView;

import org.json.JSONArray;
import org.json.JSONObject;

import java.util.ArrayList;
import java.util.List;

public class TouchControlsView extends View {
    private static final String PREFS_NAME = "porthub_touch_layout_v1";
    private static final String KEY_LAYOUT = "layout_json";

    private static class KeyOption {
        final String name;
        final String defaultLabel;
        final int keyCode;
        final int mouseBtn;

        KeyOption(String name, String defaultLabel, int keyCode, int mouseBtn) {
            this.name = name;
            this.defaultLabel = defaultLabel;
            this.keyCode = keyCode;
            this.mouseBtn = mouseBtn;
        }

        @Override public String toString() { return name; }
    }

    private static final KeyOption[] KEY_OPTIONS = new KeyOption[] {
        new KeyOption("Space (Jump)", "JMP", KeyEvent.KEYCODE_SPACE, 0),
        new KeyOption("Enter (OK)", "OK", KeyEvent.KEYCODE_ENTER, 0),
        new KeyOption("Escape (Pause / Back)", "ESC", KeyEvent.KEYCODE_ESCAPE, 0),
        new KeyOption("Left Shift (Boost)", "BST", KeyEvent.KEYCODE_SHIFT_LEFT, 0),
        new KeyOption("Left Ctrl (Slide / Manual)", "SLD", KeyEvent.KEYCODE_CTRL_LEFT, 0),
        new KeyOption("Tab", "TAB", KeyEvent.KEYCODE_TAB, 0),
        new KeyOption("Left Alt", "ALT", KeyEvent.KEYCODE_ALT_LEFT, 0),
        new KeyOption("Arrow Up", "\u25B2", KeyEvent.KEYCODE_DPAD_UP, 0),
        new KeyOption("Arrow Down", "\u25BC", KeyEvent.KEYCODE_DPAD_DOWN, 0),
        new KeyOption("Arrow Left", "\u25C0", KeyEvent.KEYCODE_DPAD_LEFT, 0),
        new KeyOption("Arrow Right", "\u25B6", KeyEvent.KEYCODE_DPAD_RIGHT, 0),
        new KeyOption("E (Spray / Interact)", "SPR", KeyEvent.KEYCODE_E, 0),
        new KeyOption("Q (Switch Movestyle)", "BRD", KeyEvent.KEYCODE_Q, 0),
        new KeyOption("F (Dance)", "DNC", KeyEvent.KEYCODE_F, 0),
        new KeyOption("W", "W", KeyEvent.KEYCODE_W, 0),
        new KeyOption("A", "A", KeyEvent.KEYCODE_A, 0),
        new KeyOption("S", "S", KeyEvent.KEYCODE_S, 0),
        new KeyOption("D", "D", KeyEvent.KEYCODE_D, 0),
        new KeyOption("J (+ Mouse Left / Trick 1)", "T1", KeyEvent.KEYCODE_J, MotionEvent.BUTTON_PRIMARY),
        new KeyOption("K (+ Mouse Right / Trick 2)", "T2", KeyEvent.KEYCODE_K, MotionEvent.BUTTON_SECONDARY),
        new KeyOption("L (Trick 3)", "T3", KeyEvent.KEYCODE_L, 0),
        new KeyOption("Mouse Left (Click)", "M1", 0, MotionEvent.BUTTON_PRIMARY),
        new KeyOption("Mouse Right", "M2", 0, MotionEvent.BUTTON_SECONDARY),
        new KeyOption("Mouse Middle", "M3", 0, MotionEvent.BUTTON_TERTIARY),
        new KeyOption("Mouse Button 4", "M4", 0, MotionEvent.BUTTON_BACK),
        new KeyOption("R", "R", KeyEvent.KEYCODE_R, 0),
        new KeyOption("C", "C", KeyEvent.KEYCODE_C, 0),
        new KeyOption("V", "V", KeyEvent.KEYCODE_V, 0),
        new KeyOption("Z", "Z", KeyEvent.KEYCODE_Z, 0),
        new KeyOption("X", "X", KeyEvent.KEYCODE_X, 0),
        new KeyOption("G", "G", KeyEvent.KEYCODE_G, 0),
        new KeyOption("H", "H", KeyEvent.KEYCODE_H, 0),
        new KeyOption("I", "I", KeyEvent.KEYCODE_I, 0),
        new KeyOption("B", "B", KeyEvent.KEYCODE_B, 0),
        new KeyOption("N", "N", KeyEvent.KEYCODE_N, 0),
        new KeyOption("M", "M", KeyEvent.KEYCODE_M, 0),
        new KeyOption("1", "1", KeyEvent.KEYCODE_1, 0),
        new KeyOption("2", "2", KeyEvent.KEYCODE_2, 0),
        new KeyOption("3", "3", KeyEvent.KEYCODE_3, 0),
        new KeyOption("4", "4", KeyEvent.KEYCODE_4, 0),
        new KeyOption("5", "5", KeyEvent.KEYCODE_5, 0),
    };

    private static class Btn {
        String label;
        float nx, ny, scale;
        int keyCode;
        int mouseBtn;
        int pid = -1;

        Btn(String label, float nx, float ny, float scale, int keyCode, int mouseBtn) {
            this.label = label;
            this.nx = nx;
            this.ny = ny;
            this.scale = scale;
            this.keyCode = keyCode;
            this.mouseBtn = mouseBtn;
        }

        float cx(int w) { return nx * w; }
        float cy(int h) { return ny * h; }
        float r(float u) { return u * 0.54f * scale; }
    }

    private final GameActivity activity;
    private final Paint bgPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint activePaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint editPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint strokePaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint editStrokePaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint knobPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint textPaint = new Paint(Paint.ANTI_ALIAS_FLAG);

    private final RectF padToggleRect = new RectF();
    private final RectF editToggleRect = new RectF();
    private final RectF addBtnRect = new RectF();
    private final RectF camBtnRect = new RectF();
    private final RectF resetBtnRect = new RectF();

    private final List<Btn> buttons = new ArrayList<>();
    private boolean controlsVisible = true;
    private boolean editMode = false;

    private int viewW = 1, viewH = 1;
    private float unit = 100f;

    // Stick state
    private boolean stickEnabled = true;
    private float stickNx = 0.12f, stickNy = 0.77f, stickScale = 1.0f;
    private float knobX, knobY;
    private int stickPid = -1;
    private boolean wHeld, aHeld, sHeld, dHeld;

    // Camera swipe state (empty screen area)
    private int camPid = -1;
    private float camLastX, camLastY;
    private float camSens = 1.25f;

    // Edit drag state
    private int editPid = -1;
    private boolean editDraggingStick = false;
    private Btn editDraggingBtn = null;
    private float editDownX, editDownY, editStartNx, editStartNy;
    private boolean editMoved = false;

    public TouchControlsView(GameActivity activity) {
        super(activity);
        this.activity = activity;
        setFocusable(false);
        setFocusableInTouchMode(false);

        bgPaint.setColor(0x55121822);
        bgPaint.setStyle(Paint.Style.FILL);

        activePaint.setColor(0x992898FF);
        activePaint.setStyle(Paint.Style.FILL);

        editPaint.setColor(0x77352410);
        editPaint.setStyle(Paint.Style.FILL);

        strokePaint.setColor(0x99FFFFFF);
        strokePaint.setStyle(Paint.Style.STROKE);

        editStrokePaint.setColor(0xEEFFAA22);
        editStrokePaint.setStyle(Paint.Style.STROKE);

        knobPaint.setColor(0xAAFFFFFF);
        knobPaint.setStyle(Paint.Style.FILL);

        textPaint.setColor(0xEEFFFFFF);
        textPaint.setTextAlign(Paint.Align.CENTER);
        textPaint.setFakeBoldText(true);
    }

    private float stickCx() { return stickNx * viewW; }
    private float stickCy() { return stickNy * viewH; }
    private float stickR() { return unit * 1.40f * stickScale; }
    private float knobR() { return unit * 0.56f * stickScale; }

    @Override
    protected void onSizeChanged(int w, int h, int oldw, int oldh) {
        super.onSizeChanged(w, h, oldw, oldh);
        if (w <= 0 || h <= 0) return;
        viewW = w;
        viewH = h;
        unit = Math.min(w, h) / 10f;

        strokePaint.setStrokeWidth(Math.max(2f, unit * 0.028f));
        editStrokePaint.setStrokeWidth(Math.max(3f, unit * 0.04f));
        textPaint.setTextSize(unit * 0.28f);

        float bw = unit * 1.02f, bh = unit * 0.48f, gap = unit * 0.12f, top = unit * 0.14f;
        float cx = w * 0.5f;
        padToggleRect.set(cx - bw - gap * 0.5f, top, cx - gap * 0.5f, top + bh);
        editToggleRect.set(cx + gap * 0.5f, top, cx + bw + gap * 0.5f, top + bh);
        addBtnRect.set(padToggleRect.left - bw - gap, top, padToggleRect.left - gap, top + bh);
        camBtnRect.set(editToggleRect.right + gap, top, editToggleRect.right + bw + gap, top + bh);
        resetBtnRect.set(camBtnRect.right + gap, top, camBtnRect.right + bw + gap, top + bh);

        if (buttons.isEmpty()) {
            if (!loadLayout()) loadDefaultLayout();
        }
        knobX = stickCx();
        knobY = stickCy();
    }

    private void loadDefaultLayout() {
        buttons.clear();
        stickEnabled = true;
        stickNx = 0.12f;
        stickNy = 0.77f;
        stickScale = 1.0f;
        camSens = 1.25f;

        buttons.add(new Btn("\u25B2", 0.12f, 0.36f, 0.85f, KeyEvent.KEYCODE_DPAD_UP, 0));
        buttons.add(new Btn("\u25BC", 0.12f, 0.54f, 0.85f, KeyEvent.KEYCODE_DPAD_DOWN, 0));
        buttons.add(new Btn("\u25C0", 0.065f, 0.45f, 0.85f, KeyEvent.KEYCODE_DPAD_LEFT, 0));
        buttons.add(new Btn("\u25B6", 0.175f, 0.45f, 0.85f, KeyEvent.KEYCODE_DPAD_RIGHT, 0));

        buttons.add(new Btn("ESC", 0.065f, 0.11f, 0.90f, KeyEvent.KEYCODE_ESCAPE, 0));
        buttons.add(new Btn("OK", 0.135f, 0.11f, 0.90f, KeyEvent.KEYCODE_ENTER, 0));

        buttons.add(new Btn("JMP", 0.90f, 0.80f, 1.35f, KeyEvent.KEYCODE_SPACE, 0));
        buttons.add(new Btn("BST", 0.80f, 0.83f, 1.05f, KeyEvent.KEYCODE_SHIFT_LEFT, 0));
        buttons.add(new Btn("SLD", 0.81f, 0.65f, 1.05f, KeyEvent.KEYCODE_CTRL_LEFT, 0));
        buttons.add(new Btn("SPR", 0.91f, 0.60f, 1.05f, KeyEvent.KEYCODE_E, 0));
        buttons.add(new Btn("BRD", 0.72f, 0.74f, 0.95f, KeyEvent.KEYCODE_Q, 0));
        buttons.add(new Btn("DNC", 0.72f, 0.56f, 0.95f, KeyEvent.KEYCODE_F, 0));
        buttons.add(new Btn("T1", 0.82f, 0.47f, 0.95f, KeyEvent.KEYCODE_J, MotionEvent.BUTTON_PRIMARY));
        buttons.add(new Btn("T2", 0.91f, 0.42f, 0.95f, KeyEvent.KEYCODE_K, MotionEvent.BUTTON_SECONDARY));
        buttons.add(new Btn("T3", 0.73f, 0.38f, 0.95f, KeyEvent.KEYCODE_L, 0));
    }

    private void saveLayout() {
        try {
            JSONObject root = new JSONObject();
            root.put("stickEnabled", stickEnabled);
            root.put("stickNx", stickNx);
            root.put("stickNy", stickNy);
            root.put("stickScale", stickScale);
            root.put("camSens", camSens);
            JSONArray arr = new JSONArray();
            for (Btn b : buttons) {
                JSONObject o = new JSONObject();
                o.put("label", b.label);
                o.put("nx", b.nx);
                o.put("ny", b.ny);
                o.put("scale", b.scale);
                o.put("keyCode", b.keyCode);
                o.put("mouseBtn", b.mouseBtn);
                arr.put(o);
            }
            root.put("buttons", arr);
            SharedPreferences sp = activity.getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE);
            sp.edit().putString(KEY_LAYOUT, root.toString()).apply();
        } catch (Exception ignored) { }
    }

    private boolean loadLayout() {
        try {
            SharedPreferences sp = activity.getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE);
            String json = sp.getString(KEY_LAYOUT, null);
            if (json == null || json.isEmpty()) return false;
            JSONObject root = new JSONObject(json);
            stickEnabled = root.optBoolean("stickEnabled", true);
            stickNx = (float) root.optDouble("stickNx", 0.12);
            stickNy = (float) root.optDouble("stickNy", 0.77);
            stickScale = (float) root.optDouble("stickScale", 1.0);
            camSens = (float) root.optDouble("camSens", 1.25);
            JSONArray arr = root.getJSONArray("buttons");
            buttons.clear();
            for (int i = 0; i < arr.length(); i++) {
                JSONObject o = arr.getJSONObject(i);
                buttons.add(new Btn(
                    o.getString("label"),
                    (float) o.getDouble("nx"),
                    (float) o.getDouble("ny"),
                    (float) o.optDouble("scale", 1.0),
                    o.getInt("keyCode"),
                    o.optInt("mouseBtn", 0)
                ));
            }
            return true;
        } catch (Exception ignored) {
            return false;
        }
    }

    @Override
    protected void onDraw(Canvas canvas) {
        super.onDraw(canvas);

        Paint topStroke = editMode ? editStrokePaint : strokePaint;
        canvas.drawRoundRect(padToggleRect, 18f, 18f, controlsVisible ? bgPaint : activePaint);
        canvas.drawRoundRect(padToggleRect, 18f, 18f, topStroke);
        drawCenteredText(canvas, controlsVisible ? "PAD" : "PAD OFF", padToggleRect.centerX(), padToggleRect.centerY());

        if (controlsVisible || editMode) {
            canvas.drawRoundRect(editToggleRect, 18f, 18f, editMode ? activePaint : bgPaint);
            canvas.drawRoundRect(editToggleRect, 18f, 18f, topStroke);
            drawCenteredText(canvas, editMode ? "DONE" : "EDIT", editToggleRect.centerX(), editToggleRect.centerY());
        }

        if (editMode) {
            canvas.drawRoundRect(addBtnRect, 18f, 18f, bgPaint);
            canvas.drawRoundRect(addBtnRect, 18f, 18f, editStrokePaint);
            drawCenteredText(canvas, "+ ADD", addBtnRect.centerX(), addBtnRect.centerY());

            canvas.drawRoundRect(camBtnRect, 18f, 18f, bgPaint);
            canvas.drawRoundRect(camBtnRect, 18f, 18f, editStrokePaint);
            drawCenteredText(canvas, "CAM", camBtnRect.centerX(), camBtnRect.centerY());

            canvas.drawRoundRect(resetBtnRect, 18f, 18f, bgPaint);
            canvas.drawRoundRect(resetBtnRect, 18f, 18f, editStrokePaint);
            drawCenteredText(canvas, "RESET", resetBtnRect.centerX(), resetBtnRect.centerY());
        }

        if (!controlsVisible && !editMode) return;

        Paint st = editMode ? editStrokePaint : strokePaint;
        Paint fill = editMode ? editPaint : bgPaint;

        if (stickEnabled) {
            float scx = stickCx(), scy = stickCy(), sr = stickR();
            canvas.drawCircle(scx, scy, sr, fill);
            canvas.drawCircle(scx, scy, sr, st);
            canvas.drawCircle(editMode ? scx : knobX, editMode ? scy : knobY, knobR(), stickPid != -1 ? activePaint : knobPaint);
        }

        for (Btn b : buttons) {
            float cx = b.cx(viewW), cy = b.cy(viewH), r = b.r(unit);
            boolean down = b.pid != -1 || b == editDraggingBtn;
            canvas.drawCircle(cx, cy, r, down ? activePaint : fill);
            canvas.drawCircle(cx, cy, r, st);
            drawCenteredText(canvas, b.label, cx, cy);
        }
    }

    private void drawCenteredText(Canvas c, String s, float cx, float cy) {
        Paint.FontMetrics fm = textPaint.getFontMetrics();
        c.drawText(s, cx, cy - (fm.ascent + fm.descent) * 0.5f, textPaint);
    }

    @Override
    public boolean onTouchEvent(MotionEvent e) {
        int action = e.getActionMasked();
        int idx = e.getActionIndex();
        int pid = e.getPointerId(idx);

        if (action == MotionEvent.ACTION_DOWN || action == MotionEvent.ACTION_POINTER_DOWN) {
            float x = e.getX(idx);
            float y = e.getY(idx);

            if (padToggleRect.contains(x, y)) {
                if (action == MotionEvent.ACTION_DOWN) {
                    controlsVisible = !controlsVisible;
                    if (!controlsVisible) { editMode = false; releaseAll(); }
                    invalidate();
                }
                return true;
            }

            if ((controlsVisible || editMode) && editToggleRect.contains(x, y)) {
                if (action == MotionEvent.ACTION_DOWN) {
                    editMode = !editMode;
                    if (editMode) {
                        controlsVisible = true;
                        releaseAll();
                    } else {
                        saveLayout();
                    }
                    invalidate();
                }
                return true;
            }

            if (editMode) {
                if (addBtnRect.contains(x, y)) {
                    if (action == MotionEvent.ACTION_DOWN) showAddDialog();
                    return true;
                }
                if (camBtnRect.contains(x, y)) {
                    if (action == MotionEvent.ACTION_DOWN) showCamSensDialog();
                    return true;
                }
                if (resetBtnRect.contains(x, y)) {
                    if (action == MotionEvent.ACTION_DOWN) showResetDialog();
                    return true;
                }
                if (action == MotionEvent.ACTION_DOWN) {
                    for (int i = buttons.size() - 1; i >= 0; i--) {
                        Btn b = buttons.get(i);
                        if (dist(x, y, b.cx(viewW), b.cy(viewH)) <= Math.max(b.r(unit) * 1.15f, unit * 0.45f)) {
                            editPid = pid;
                            editDraggingBtn = b;
                            editDraggingStick = false;
                            editDownX = x;
                            editDownY = y;
                            editStartNx = b.nx;
                            editStartNy = b.ny;
                            editMoved = false;
                            invalidate();
                            return true;
                        }
                    }
                    if (stickEnabled && dist(x, y, stickCx(), stickCy()) <= stickR() * 1.15f) {
                        editPid = pid;
                        editDraggingStick = true;
                        editDraggingBtn = null;
                        editDownX = x;
                        editDownY = y;
                        editStartNx = stickNx;
                        editStartNy = stickNy;
                        editMoved = false;
                        invalidate();
                        return true;
                    }
                }
                return true;
            }

            if (!controlsVisible) return false;

            if (stickEnabled && stickPid == -1 && dist(x, y, stickCx(), stickCy()) <= stickR() * 1.35f) {
                stickPid = pid;
                updateStick(x, y);
                invalidate();
                return true;
            }

            for (Btn b : buttons) {
                if (b.pid == -1 && dist(x, y, b.cx(viewW), b.cy(viewH)) <= b.r(unit) * 1.18f) {
                    b.pid = pid;
                    pressBtn(b, true);
                    invalidate();
                    return true;
                }
            }

            // Empty screen area = smooth relative camera look (simultaneous with buttons & stick!)
            if (camPid == -1) {
                camPid = pid;
                camLastX = x;
                camLastY = y;
            }
            return true;
        }

        if (action == MotionEvent.ACTION_MOVE) {
            if (editMode && editPid != -1) {
                int eIdx = e.findPointerIndex(editPid);
                if (eIdx >= 0) {
                    float x = e.getX(eIdx);
                    float y = e.getY(eIdx);
                    if (dist(x, y, editDownX, editDownY) > unit * 0.14f) editMoved = true;
                    if (editMoved) {
                        float nx = clamp(editStartNx + (x - editDownX) / viewW, 0.03f, 0.97f);
                        float ny = clamp(editStartNy + (y - editDownY) / viewH, 0.05f, 0.95f);
                        if (editDraggingStick) {
                            stickNx = nx;
                            stickNy = ny;
                            knobX = stickCx();
                            knobY = stickCy();
                        } else if (editDraggingBtn != null) {
                            editDraggingBtn.nx = nx;
                            editDraggingBtn.ny = ny;
                        }
                        invalidate();
                    }
                }
                return true;
            }

            if (!controlsVisible) return false;

            if (stickPid != -1) {
                int sIdx = e.findPointerIndex(stickPid);
                if (sIdx >= 0) {
                    updateStick(e.getX(sIdx), e.getY(sIdx));
                    invalidate();
                }
            }

            if (camPid != -1) {
                int cIdx = e.findPointerIndex(camPid);
                if (cIdx >= 0) {
                    float x = e.getX(cIdx);
                    float y = e.getY(cIdx);
                    float dx = x - camLastX;
                    float dy = y - camLastY;
                    camLastX = x;
                    camLastY = y;
                    if (dx != 0f || dy != 0f) {
                        activity.moveMouseBy(dx * camSens, dy * camSens);
                    }
                }
            }
            return true;
        }

        if (action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_POINTER_UP) {
            if (editMode && pid == editPid) {
                boolean wasTap = !editMoved;
                Btn tappedBtn = editDraggingBtn;
                boolean tappedStick = editDraggingStick;
                editPid = -1;
                editDraggingBtn = null;
                editDraggingStick = false;
                if (wasTap) {
                    if (tappedBtn != null) showEditButtonDialog(tappedBtn);
                    else if (tappedStick) showEditStickDialog();
                } else {
                    saveLayout();
                }
                invalidate();
                return true;
            }

            if (pid == camPid) {
                camPid = -1;
                return true;
            }

            boolean handled = false;
            if (pid == stickPid) {
                stickPid = -1;
                resetStick();
                handled = true;
            }
            for (Btn b : buttons) {
                if (b.pid == pid) {
                    b.pid = -1;
                    pressBtn(b, false);
                    handled = true;
                }
            }
            if (handled) invalidate();
            return handled || controlsVisible;
        }

        if (action == MotionEvent.ACTION_CANCEL) {
            editPid = -1;
            editDraggingBtn = null;
            editDraggingStick = false;
            camPid = -1;
            releaseAll();
            return true;
        }

        return false;
    }

    private void showCamSensDialog() {
        LinearLayout layout = new LinearLayout(activity);
        layout.setOrientation(LinearLayout.VERTICAL);
        int pad = (int) (unit * 0.28f);
        layout.setPadding(pad, pad, pad, pad);

        final int initProg = Math.max(0, Math.min(250, Math.round(camSens * 100f) - 50));
        final TextView tv = new TextView(activity);
        tv.setText("Скорость камеры: " + (50 + initProg) + "%");
        layout.addView(tv);

        final SeekBar seek = new SeekBar(activity);
        seek.setMax(250); // 50%..300%
        seek.setProgress(initProg);
        seek.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
            @Override public void onProgressChanged(SeekBar sb, int p, boolean fromUser) { tv.setText("Скорость камеры: " + (50 + p) + "%"); }
            @Override public void onStartTrackingTouch(SeekBar sb) { }
            @Override public void onStopTrackingTouch(SeekBar sb) { }
        });
        layout.addView(seek);

        new AlertDialog.Builder(activity, android.R.style.Theme_DeviceDefault_Dialog_Alert)
            .setTitle("Чувствительность камеры")
            .setView(layout)
            .setPositiveButton("Сохранить", (d, w) -> {
                camSens = (50 + seek.getProgress()) / 100f;
                saveLayout();
            })
            .setNegativeButton("Отмена", null)
            .show();
    }

    private void showAddDialog() {
        LinearLayout layout = new LinearLayout(activity);
        layout.setOrientation(LinearLayout.VERTICAL);
        int pad = (int) (unit * 0.28f);
        layout.setPadding(pad, pad, pad, pad);

        TextView t1 = new TextView(activity);
        t1.setText("Клавиша / действие:");
        layout.addView(t1);

        final Spinner spinner = new Spinner(activity);
        spinner.setAdapter(new ArrayAdapter<>(activity, android.R.layout.simple_spinner_dropdown_item, KEY_OPTIONS));
        layout.addView(spinner);

        TextView t2 = new TextView(activity);
        t2.setText("Подпись на кнопке:");
        layout.addView(t2);

        final EditText labelInput = new EditText(activity);
        labelInput.setInputType(InputType.TYPE_CLASS_TEXT);
        labelInput.setText(KEY_OPTIONS[0].defaultLabel);
        layout.addView(labelInput);

        spinner.setOnItemSelectedListener(new AdapterView.OnItemSelectedListener() {
            @Override public void onItemSelected(AdapterView<?> p, View v, int pos, long id) {
                labelInput.setText(KEY_OPTIONS[pos].defaultLabel);
            }
            @Override public void onNothingSelected(AdapterView<?> p) { }
        });

        final TextView sizeText = new TextView(activity);
        sizeText.setText("Размер: 100%");
        layout.addView(sizeText);

        final SeekBar sizeSeek = new SeekBar(activity);
        sizeSeek.setMax(150);
        sizeSeek.setProgress(50);
        sizeSeek.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
            @Override public void onProgressChanged(SeekBar sb, int p, boolean fromUser) { sizeText.setText("Размер: " + (50 + p) + "%"); }
            @Override public void onStartTrackingTouch(SeekBar sb) { }
            @Override public void onStopTrackingTouch(SeekBar sb) { }
        });
        layout.addView(sizeSeek);

        new AlertDialog.Builder(activity, android.R.style.Theme_DeviceDefault_Dialog_Alert)
            .setTitle("Добавить кнопку")
            .setView(layout)
            .setPositiveButton("Добавить", (d, w) -> {
                KeyOption opt = (KeyOption) spinner.getSelectedItem();
                String lbl = labelInput.getText().toString().trim();
                if (lbl.isEmpty()) lbl = opt.defaultLabel;
                float sc = (50 + sizeSeek.getProgress()) / 100f;
                buttons.add(new Btn(lbl, 0.50f, 0.50f, sc, opt.keyCode, opt.mouseBtn));
                saveLayout();
                invalidate();
            })
            .setNegativeButton("Отмена", null)
            .show();
    }

    private void showEditButtonDialog(final Btn b) {
        LinearLayout layout = new LinearLayout(activity);
        layout.setOrientation(LinearLayout.VERTICAL);
        int pad = (int) (unit * 0.28f);
        layout.setPadding(pad, pad, pad, pad);

        TextView t1 = new TextView(activity);
        t1.setText("Клавиша / действие:");
        layout.addView(t1);

        final Spinner spinner = new Spinner(activity);
        spinner.setAdapter(new ArrayAdapter<>(activity, android.R.layout.simple_spinner_dropdown_item, KEY_OPTIONS));
        int currentIdx = 0;
        for (int i = 0; i < KEY_OPTIONS.length; i++) {
            if (KEY_OPTIONS[i].keyCode == b.keyCode && KEY_OPTIONS[i].mouseBtn == b.mouseBtn) {
                currentIdx = i;
                break;
            }
        }
        spinner.setSelection(currentIdx);
        layout.addView(spinner);

        TextView t2 = new TextView(activity);
        t2.setText("Подпись на кнопке:");
        layout.addView(t2);

        final EditText labelInput = new EditText(activity);
        labelInput.setInputType(InputType.TYPE_CLASS_TEXT);
        labelInput.setText(b.label);
        layout.addView(labelInput);

        final int initProg = Math.max(0, Math.min(150, Math.round(b.scale * 100f) - 50));
        final TextView sizeText = new TextView(activity);
        sizeText.setText("Размер: " + (50 + initProg) + "%");
        layout.addView(sizeText);

        final SeekBar sizeSeek = new SeekBar(activity);
        sizeSeek.setMax(150);
        sizeSeek.setProgress(initProg);
        sizeSeek.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
            @Override public void onProgressChanged(SeekBar sb, int p, boolean fromUser) { sizeText.setText("Размер: " + (50 + p) + "%"); }
            @Override public void onStartTrackingTouch(SeekBar sb) { }
            @Override public void onStopTrackingTouch(SeekBar sb) { }
        });
        layout.addView(sizeSeek);

        new AlertDialog.Builder(activity, android.R.style.Theme_DeviceDefault_Dialog_Alert)
            .setTitle("Настройка кнопки: " + b.label)
            .setView(layout)
            .setPositiveButton("Сохранить", (d, w) -> {
                KeyOption opt = (KeyOption) spinner.getSelectedItem();
                b.keyCode = opt.keyCode;
                b.mouseBtn = opt.mouseBtn;
                String lbl = labelInput.getText().toString().trim();
                if (!lbl.isEmpty()) b.label = lbl;
                b.scale = (50 + sizeSeek.getProgress()) / 100f;
                saveLayout();
                invalidate();
            })
            .setNeutralButton("Удалить", (d, w) -> {
                buttons.remove(b);
                saveLayout();
                invalidate();
            })
            .setNegativeButton("Отмена", null)
            .show();
    }

    private void showEditStickDialog() {
        LinearLayout layout = new LinearLayout(activity);
        layout.setOrientation(LinearLayout.VERTICAL);
        int pad = (int) (unit * 0.28f);
        layout.setPadding(pad, pad, pad, pad);

        final int initProg = Math.max(0, Math.min(150, Math.round(stickScale * 100f) - 50));
        final TextView sizeText = new TextView(activity);
        sizeText.setText("Размер стика: " + (50 + initProg) + "%");
        layout.addView(sizeText);

        final SeekBar sizeSeek = new SeekBar(activity);
        sizeSeek.setMax(150);
        sizeSeek.setProgress(initProg);
        sizeSeek.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
            @Override public void onProgressChanged(SeekBar sb, int p, boolean fromUser) { sizeText.setText("Размер стика: " + (50 + p) + "%"); }
            @Override public void onStartTrackingTouch(SeekBar sb) { }
            @Override public void onStopTrackingTouch(SeekBar sb) { }
        });
        layout.addView(sizeSeek);

        new AlertDialog.Builder(activity, android.R.style.Theme_DeviceDefault_Dialog_Alert)
            .setTitle("Настройка стика (WASD)")
            .setView(layout)
            .setPositiveButton("Сохранить", (d, w) -> {
                stickScale = (50 + sizeSeek.getProgress()) / 100f;
                saveLayout();
                invalidate();
            })
            .setNeutralButton("Скрыть стик", (d, w) -> {
                stickEnabled = false;
                saveLayout();
                invalidate();
            })
            .setNegativeButton("Отмена", null)
            .show();
    }

    private void showResetDialog() {
        new AlertDialog.Builder(activity, android.R.style.Theme_DeviceDefault_Dialog_Alert)
            .setTitle("Сбросить раскладку?")
            .setMessage("Вернуть стандартное расположение кнопок и стика?")
            .setPositiveButton("Сбросить", (d, w) -> {
                loadDefaultLayout();
                knobX = stickCx();
                knobY = stickCy();
                saveLayout();
                invalidate();
            })
            .setNegativeButton("Отмена", null)
            .show();
    }

    private static float clamp(float v, float min, float max) {
        return Math.max(min, Math.min(max, v));
    }

    private static float dist(float x1, float y1, float x2, float y2) {
        float dx = x1 - x2, dy = y1 - y2;
        return (float) Math.hypot(dx, dy);
    }

    private void updateStick(float x, float y) {
        float scx = stickCx(), scy = stickCy(), sr = stickR();
        float dx = x - scx;
        float dy = y - scy;
        float d = (float) Math.hypot(dx, dy);
        if (d > sr && d > 0f) {
            dx = dx / d * sr;
            dy = dy / d * sr;
        }
        knobX = scx + dx;
        knobY = scy + dy;

        float nx = sr > 0f ? dx / sr : 0f;
        float ny = sr > 0f ? dy / sr : 0f;
        float dz = 0.28f;
        setStickKeys(ny < -dz, nx < -dz, ny > dz, nx > dz);
    }

    private void resetStick() {
        knobX = stickCx();
        knobY = stickCy();
        setStickKeys(false, false, false, false);
    }

    private void setStickKeys(boolean w, boolean a, boolean s, boolean d) {
        if (w != wHeld) { wHeld = w; activity.sendKey(KeyEvent.KEYCODE_W, w); }
        if (a != aHeld) { aHeld = a; activity.sendKey(KeyEvent.KEYCODE_A, a); }
        if (s != sHeld) { sHeld = s; activity.sendKey(KeyEvent.KEYCODE_S, s); }
        if (d != dHeld) { dHeld = d; activity.sendKey(KeyEvent.KEYCODE_D, d); }
    }

    private void pressBtn(Btn b, boolean down) {
        if (b.keyCode != 0) activity.sendKey(b.keyCode, down);
        if (b.mouseBtn != 0) activity.sendMouseButton(b.mouseBtn, down);
    }

    public void releaseAll() {
        camPid = -1;
        if (stickPid != -1 || wHeld || aHeld || sHeld || dHeld) {
            stickPid = -1;
            resetStick();
        }
        for (Btn b : buttons) {
            if (b.pid != -1) {
                b.pid = -1;
                pressBtn(b, false);
            }
        }
        invalidate();
    }
}
