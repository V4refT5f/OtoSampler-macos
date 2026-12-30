// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "Theme.h"

namespace oto::ui
{
// Implemented by the editor: context menu of a value box (the box keeps the keyboard focus while it is open)
struct TextMenuHost
{
    virtual ~TextMenuHost() = default;
    virtual void showTextMenu (juce::TextEditor& box, juce::Point<int> pos) = 0;
    virtual bool textMenuKey (const juce::KeyPress&) = 0;
    virtual void hideTextMenu() = 0;
};

// Text box of a knob. A right click asks the editor for its own context menu instead of the stock JUCE popup.
class ValueBox : public juce::TextEditor
{
public:
    using juce::TextEditor::newTransaction;

    std::function<void (juce::Point<int>)> onContext;
    std::function<bool (const juce::KeyPress&)> onMenuKey;   // keys go to the open menu first

    void mouseDown (const juce::MouseEvent& e) override
    {
        popupClick = e.mods.isPopupMenu();
        if (popupClick) { if (onContext) onContext (e.getPosition()); return; }
        juce::TextEditor::mouseDown (e);
    }
    void mouseDrag (const juce::MouseEvent& e) override { if (! popupClick) juce::TextEditor::mouseDrag (e); }
    void mouseUp (const juce::MouseEvent& e) override { if (! popupClick) juce::TextEditor::mouseUp (e); }
    void mouseDoubleClick (const juce::MouseEvent& e) override { if (! e.mods.isPopupMenu()) juce::TextEditor::mouseDoubleClick (e); }
    bool keyPressed (const juce::KeyPress& k) override
    {
        if (onMenuKey && onMenuKey (k)) return true;
        return juce::TextEditor::keyPressed (k);
    }

    // rounded like the buttons and panels
    void paint (juce::Graphics& g) override
    {
        g.setColour (pal().containerHigh);
        g.fillRoundedRectangle (getLocalBounds().toFloat(), radius());
        juce::TextEditor::paint (g);
    }
    void paintOverChildren (juce::Graphics& g) override
    {
        g.setColour (pal().primary);
        g.drawRoundedRectangle (getLocalBounds().toFloat().reduced (0.75f), radius() - 0.75f, 1.5f);
    }

private:
    float radius() const { return (float) getHeight() * 0.5f; }
    bool popupClick = false;
};

// ------------------------- Knob -------------------------
class Knob : public AnimatedBase
{
public:
    static constexpr int kWidth = 80, kHeight = 106;

    Knob (juce::RangedAudioParameter& p, juce::String name, bool bipolarArc = false)
        : param (p), label (std::move (name)), bipolar (bipolarArc),
          attachment (p, [this] (float v) { normTarget = param.convertTo0to1 (v); wake(); }, nullptr)
    {
        attachment.sendInitialUpdate();
        normDisp = normTarget;
        setSize (kWidth, kHeight);
    }

    void paint (juce::Graphics& g) override
    {
        const auto& P = pal();
        const auto b = getLocalBounds().toFloat();
        const float dial = 58.f;
        const auto dialBox = juce::Rectangle<float> (b.getX(), b.getY(), b.getWidth(), 74.f).withSizeKeepingCentre (dial, dial);
        const auto c = dialBox.getCentre();
        const float R = dial * 0.5f - 2.f, bodyR = R - 8.f;
        constexpr float a0 = -2.35619449f, span = 4.71238898f;

        g.saveState();
        g.addTransform (juce::AffineTransform::scale (scale.x, scale.x, c.x, c.y));

        juce::Path track;
        track.addCentredArc (c.x, c.y, R, R, 0.f, a0, a0 + span, true);
        g.setColour (P.outlineVariant);
        g.strokePath (track, juce::PathStrokeType (4.f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

        const float origin = bipolar ? 0.5f : 0.f;
        const float lo = juce::jmin (origin, normDisp), hi = juce::jmax (origin, normDisp);
        if (hi - lo > 0.003f)
        {
            juce::Path v;
            v.addCentredArc (c.x, c.y, R, R, 0.f, a0 + span * lo, a0 + span * hi, true);
            g.setColour (P.primary);
            g.strokePath (v, juce::PathStrokeType (4.f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        }

        g.setColour (P.containerHigh.interpolatedWith (P.primaryContainer, hoverMix));
        g.fillEllipse (c.x - bodyR, c.y - bodyR, bodyR * 2.f, bodyR * 2.f);

        const float ang = a0 + span * normDisp;
        juce::Path ind;
        ind.startNewSubPath (c.x + std::sin (ang) * bodyR * 0.32f, c.y - std::cos (ang) * bodyR * 0.32f);
        ind.lineTo (c.x + std::sin (ang) * bodyR * 0.82f, c.y - std::cos (ang) * bodyR * 0.82f);
        g.setColour (P.onSurface.interpolatedWith (P.onPrimaryContainer, hoverMix));
        g.strokePath (ind, juce::PathStrokeType (3.f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        g.restoreState();

        if (box == nullptr)
        {
            g.setColour (P.onSurface);
            g.setFont (font (12.5f, true));
            g.drawText (param.getCurrentValueAsText(), juce::Rectangle<int> (0, 75, getWidth(), 16), juce::Justification::centred);
        }
        g.setColour (P.onSurfaceVariant);
        g.setFont (font (11.5f));
        g.drawText (label, juce::Rectangle<int> (0, 91, getWidth(), 14), juce::Justification::centred);
    }

    // Optional limiter applied to every value this knob writes (real parameter units)
    std::function<float (float)> limitValue;

    // Optional coarse step (real parameter units). While Shift is held, dragging / wheel only lands on multiples of
    // this step (0 = disabled, Shift = fine drag).
    float shiftStep = 0.f;

    // Drag distance (pixels) for the full range of the parameter; wide ranges use a larger value to keep the
    // resolution per unit the same
    float dragPixels = 240.f;

    void mouseEnter (const juce::MouseEvent&) override { hover = true; wake(); }
    void mouseExit  (const juce::MouseEvent&) override { hover = false; wake(); }

    void mouseDown (const juce::MouseEvent& e) override
    {
        if (e.mods.isPopupMenu())                            // right click = type a value
        {
            openTextBox();
            return;
        }
        if (e.mods.isCtrlDown() || e.mods.isCommandDown())   // Ctrl+click = reset
        {
            attachment.setValueAsCompleteGesture (param.convertFrom0to1 (param.getDefaultValue()));
            return;
        }
        if (juce::Rectangle<int> (0, 72, getWidth(), 20).contains (e.getPosition()))   // left click on the number = type a value
        {
            openTextBox();
            return;
        }
        pressed = true; dragStart = normTarget;
        attachment.beginGesture();
        e.source.enableUnboundedMouseMovement (true);
        wake();
    }
    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (! pressed) return;
        const bool stepped = shiftStep > 0.f && e.mods.isShiftDown();
        const float d = (float) (e.getDistanceFromDragStartX() - e.getDistanceFromDragStartY())
                        / ((e.mods.isShiftDown() && ! stepped) ? dragPixels * 3.75f : dragPixels);
        if (stepped) setStepped (dragStart + d);
        else         setNorm (dragStart + d, true);
    }
    void mouseUp (const juce::MouseEvent& e) override
    {
        if (! pressed) return;
        pressed = false;
        attachment.endGesture();
        e.source.enableUnboundedMouseMovement (false);
        wake();
    }
    void mouseDoubleClick (const juce::MouseEvent& e) override   // double click = reset to the default value
    {
        if (e.mods.isPopupMenu() || juce::Rectangle<int> (0, 72, getWidth(), 20).contains (e.getPosition())) return;
        const float def = param.convertFrom0to1 (param.getDefaultValue());
        if (pressed) { attachment.setValueAsPartOfGesture (def); dragStart = normTarget; }
        else         attachment.setValueAsCompleteGesture (def);
    }
    void mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& w) override
    {
        if (shiftStep > 0.f && e.mods.isShiftDown())        // Shift + wheel = one step per notch
        {
            const float dy = w.deltaY != 0.f ? w.deltaY : w.deltaX;
            wheelAcc += w.isReversed ? -dy : dy;            // smooth-scrolling devices send many tiny deltas
            const int n = (int) (wheelAcc / 0.3f);
            if (n == 0) return;
            wheelAcc -= (float) n * 0.3f;
            const auto range = param.getNormalisableRange();
            const float cur = param.convertFrom0to1 (normTarget);
            float k = n > 0 ? std::floor (cur / shiftStep) + (float) n : std::ceil (cur / shiftStep) + (float) n;
            k = juce::jlimit (std::ceil (range.start / shiftStep), std::floor (range.end / shiftStep), k);
            float real = range.snapToLegalValue (k * shiftStep);
            if (limitValue) real = limitValue (real);
            attachment.setValueAsCompleteGesture (real);
            return;
        }
        setNorm (normTarget + w.deltaY * (w.isReversed ? -0.15f : 0.15f) * (240.f / dragPixels), false);
    }

private:
    void setNorm (float n, bool partOfGesture)
    {
        n = juce::jlimit (0.f, 1.f, n);
        float real = param.getNormalisableRange().snapToLegalValue (param.convertFrom0to1 (n));
        if (limitValue) real = limitValue (real);
        if (partOfGesture) attachment.setValueAsPartOfGesture (real);
        else               attachment.setValueAsCompleteGesture (real);
    }

    // Shift drag: only multiples of shiftStep, kept inside the parameter range
    void setStepped (float n)
    {
        const auto range = param.getNormalisableRange();
        const float raw = param.convertFrom0to1 (juce::jlimit (0.f, 1.f, n));
        const float lo = std::ceil (range.start / shiftStep), hi = std::floor (range.end / shiftStep);
        float k = std::round (raw / shiftStep);
        k = lo <= hi ? juce::jlimit (lo, hi, k) : k;
        float real = range.snapToLegalValue (k * shiftStep);
        if (limitValue) real = limitValue (real);
        attachment.setValueAsPartOfGesture (real);
    }

    bool stepAnimation (float dt) override
    {
        const float target = anim (pressed ? 1.07f : (hover ? 1.16f : 1.f));
        scale.step (target, 260.f, 15.f, dt);
        if (animationsEnabled())
        {
            hoverMix += ((hover ? 1.f : 0.f) - hoverMix) * 0.12f;
            normDisp += (normTarget - normDisp) * 0.18f;
        }
        else { hoverMix = hover ? 1.f : 0.f; normDisp = normTarget; }
        const bool busy = ! scale.settled (target) || std::abs (hoverMix - (hover ? 1.f : 0.f)) > 0.004f
                          || std::abs (normDisp - normTarget) > 0.0006f;
        if (! busy) { scale.snap (target); hoverMix = hover ? 1.f : 0.f; normDisp = normTarget; }
        return busy;
    }

    void openTextBox()
    {
        if (box != nullptr) { box->grabKeyboardFocus(); return; }
        box = std::make_unique<ValueBox>();
        box->setPopupMenuEnabled (false);
        box->onContext = [this] (juce::Point<int> p) { if (auto* h = findParentComponentOfClass<TextMenuHost>()) h->showTextMenu (*box, p); };
        box->onMenuKey = [this] (const juce::KeyPress& k) { auto* h = findParentComponentOfClass<TextMenuHost>(); return h != nullptr && h->textMenuKey (k); };
        const auto& P = pal();
        box->setFont (font (13.f, true));
        box->setJustification (juce::Justification::centred);
        box->setColour (juce::TextEditor::backgroundColourId, juce::Colours::transparentBlack);
        box->setIndents (4, 0);
        box->setBorder ({});
        box->setColour (juce::TextEditor::textColourId, P.onSurface);
        box->setColour (juce::CaretComponent::caretColourId, P.primary);
        box->setColour (juce::TextEditor::highlightColourId, P.primaryContainer);
        box->setColour (juce::TextEditor::highlightedTextColourId, P.onPrimaryContainer);
        box->setText (param.getCurrentValueAsText(), false);
        box->setBounds (2, 72, getWidth() - 4, 20);
        addAndMakeVisible (*box);
        box->grabKeyboardFocus();
        box->selectAll();
        box->onReturnKey = [this] { finish (true); };
        box->onEscapeKey = [this] { finish (false); };
        box->onFocusLost = [this] { finish (true); };
        repaint();
    }
    void finish (bool commit)
    {
        if (box == nullptr) return;
        const auto text = box->getText();
        juce::Component::SafePointer<Knob> safe (this);
        juce::MessageManager::callAsync ([safe, text, commit]
        {
            if (safe == nullptr || safe->box == nullptr) return;
            if (auto* h = safe->findParentComponentOfClass<TextMenuHost>()) h->hideTextMenu();
            safe->box.reset();
            if (commit)
            {
                const float n = safe->param.getValueForText (text);
                float real = safe->param.getNormalisableRange().snapToLegalValue (safe->param.convertFrom0to1 (n));
                if (safe->limitValue) real = safe->limitValue (real);
                safe->attachment.setValueAsCompleteGesture (real);
            }
            safe->repaint();
        });
    }

    juce::RangedAudioParameter& param;
    juce::String label;
    bool bipolar;
    float normTarget = 0.f, normDisp = 0.f, dragStart = 0.f, hoverMix = 0.f, wheelAcc = 0.f;
    bool hover = false, pressed = false;
    Spring scale { 1.f, 0.f };
    std::unique_ptr<ValueBox> box;
    juce::ParameterAttachment attachment;
};

// ------------------------- Switch (M3 style) -------------------------
class ToggleSwitch : public AnimatedBase
{
public:
    ToggleSwitch (juce::RangedAudioParameter& p, juce::String text = {})
        : param (p), label (std::move (text)),
          attachment (p, [this] (float v) { on = v > 0.5f; wake(); }, nullptr)
    {
        attachment.sendInitialUpdate();
        thumb.snap (on ? 1.f : 0.f);
        setMouseCursor (juce::MouseCursor::PointingHandCursor);
    }

    int getIdealWidth() const { return 44 + (label.isEmpty() ? 0 : 10 + (int) std::ceil (juce::GlyphArrangement::getStringWidth (font (13.f), label))); }

    void paint (juce::Graphics& g) override
    {
        const auto& P = pal();
        const float t = juce::jlimit (0.f, 1.f, thumb.x);
        const auto tr = juce::Rectangle<float> (2.f, ((float) getHeight() - 24.f) * 0.5f, 40.f, 24.f);

        g.setColour (P.containerHigh.interpolatedWith (P.primary, t));
        g.fillRoundedRectangle (tr, 12.f);
        if (t < 0.99f)
        {
            g.setColour (P.outline.withAlpha (1.f - t));
            g.drawRoundedRectangle (tr.reduced (1.f), 11.f, 2.f);
        }
        const float cx = tr.getX() + 12.f + 16.f * thumb.x;
        const float rad = (6.5f + 2.5f * t) * juce::jmax (0.6f, grow.x);
        g.setColour (P.outline.interpolatedWith (P.onPrimary, t));
        g.fillEllipse (cx - rad, tr.getCentreY() - rad, rad * 2.f, rad * 2.f);

        if (label.isNotEmpty())
        {
            g.setColour (P.onSurface);
            g.setFont (font (13.f));
            g.drawText (label, juce::Rectangle<int> (54, 0, getWidth() - 54, getHeight()), juce::Justification::centredLeft);
        }
    }
    void mouseEnter (const juce::MouseEvent&) override { hover = true; wake(); }
    void mouseExit  (const juce::MouseEvent&) override { hover = false; pressed = false; wake(); }
    void mouseDown  (const juce::MouseEvent&) override { pressed = true; wake(); }
    void mouseUp (const juce::MouseEvent& e) override
    {
        const bool inside = getLocalBounds().contains (e.getPosition());
        pressed = false;
        if (inside) attachment.setValueAsCompleteGesture (on ? 0.f : 1.f);
        wake();
    }

private:
    bool stepAnimation (float dt) override
    {
        const float tt = on ? 1.f : 0.f, tg = anim (pressed ? 1.3f : (hover ? 1.18f : 1.f));
        thumb.step (tt, 420.f, 22.f, dt);
        grow.step (tg, 300.f, 16.f, dt);
        return ! thumb.settled (tt) || ! grow.settled (tg);
    }
    juce::RangedAudioParameter& param;
    juce::String label;
    bool on = false, hover = false, pressed = false;
    Spring thumb, grow { 1.f, 0.f };
    juce::ParameterAttachment attachment;
};

// ------------------------- Segmented selector -------------------------
class Segmented : public AnimatedBase
{
public:
    Segmented (juce::RangedAudioParameter& p, juce::StringArray names)
        : items (std::move (names)),
          attachment (p, [this] (float v) { index = juce::jlimit (0, items.size() - 1, (int) std::lround (v)); wake(); }, nullptr)
    {
        attachment.sendInitialUpdate();
        pos.snap ((float) index);
        setMouseCursor (juce::MouseCursor::PointingHandCursor);
    }
    void paint (juce::Graphics& g) override
    {
        const auto& P = pal();
        const auto b = getLocalBounds().toFloat();
        const float w = b.getWidth() / (float) items.size();
        g.setColour (P.outline);
        g.drawRoundedRectangle (b.reduced (0.5f), b.getHeight() * 0.5f, 1.f);
        g.setColour (P.primaryContainer);
        g.fillRoundedRectangle (juce::Rectangle<float> (pos.x * w + 3.f, 3.f, w - 6.f, b.getHeight() - 6.f), (b.getHeight() - 6.f) * 0.5f);
        g.setFont (font (12.5f, true));
        for (int i = 0; i < items.size(); ++i)
        {
            const float sel = juce::jlimit (0.f, 1.f, 1.f - std::abs (pos.x - (float) i));
            g.setColour (P.onSurfaceVariant.interpolatedWith (P.onPrimaryContainer, sel));
            g.drawText (items[i], juce::Rectangle<float> ((float) i * w, 0.f, w, b.getHeight()), juce::Justification::centred);
        }
    }
    void mouseUp (const juce::MouseEvent& e) override
    {
        if (! getLocalBounds().contains (e.getPosition())) return;
        const int i = juce::jlimit (0, items.size() - 1, (int) ((float) e.x / ((float) getWidth() / (float) items.size())));
        attachment.setValueAsCompleteGesture ((float) i);
    }
private:
    bool stepAnimation (float dt) override { pos.step ((float) index, 380.f, 20.f, dt); return ! pos.settled ((float) index); }
    juce::StringArray items;
    int index = 0;
    Spring pos;
    juce::ParameterAttachment attachment;
};

// ------------------------- Segmented switch without a parameter (Wave / Spec) -------------------------
// The pill is a "liquid" blob: its leading edge runs ahead and the trailing edge follows, so it stretches while it travels and
// then settles with a small bounce. It never leaves the track (an overshoot at the first / last item pushes the whole pill back
// inside instead of cutting one side off). Pressing squeezes the pill, hovering lights the item under the pointer and the label
// that the pill covers pops a little.
class SegmentedBase : public AnimatedBase
{
public:
    int getIndex() const noexcept { return index; }

    void paint (juce::Graphics& g) override
    {
        const auto& P = pal();
        const auto b = getLocalBounds().toFloat();
        const int n = items.size();
        if (n <= 0) return;
        const float w = b.getWidth() / (float) n, h = b.getHeight();

        if (filledTrack) { g.setColour (P.container); g.fillRoundedRectangle (b, h * 0.5f); }
        else             { g.setColour (P.outline); g.drawRoundedRectangle (b.reduced (0.5f), h * 0.5f, 1.f); }

        if (hoverShown >= 0 && hoverShown != index && hoverA > 0.01f)
        {
            g.setColour (P.onSurface.withAlpha (0.09f * hoverA));
            g.fillRoundedRectangle (juce::Rectangle<float> ((float) hoverShown * w + 3.f, 3.f, w - 6.f, h - 6.f), (h - 6.f) * 0.5f);
        }

        // pill: keep its width, but never outside the track
        float l = left.x, r = right.x;
        if (l < 0.f)        { r -= l; l = 0.f; }
        if (r > (float) n)  { l -= r - (float) n; r = (float) n; }
        l = juce::jmax (0.f, l);
        const float stretch = juce::jlimit (0.f, 1.f, (r - l) - 1.f);          // how much longer than one item
        const float sq = juce::jlimit (0.f, 1.f, press.x);
        const float inX = 3.f + 1.8f * sq, inY = 3.f + 1.6f * stretch + 1.4f * sq;   // longer -> a bit thinner, pressed -> smaller
        const auto pill = juce::Rectangle<float> (l * w + inX, inY, juce::jmax (6.f, (r - l) * w - 2.f * inX), juce::jmax (6.f, h - 2.f * inY));
        g.setColour (filledTrack ? P.primary : P.primaryContainer);
        g.fillRoundedRectangle (pill, pill.getHeight() * 0.5f);

        g.setFont (font (fontSize, true));
        const auto selCol = filledTrack ? P.onPrimary : P.onPrimaryContainer;
        for (int i = 0; i < n; ++i)
        {
            const float cover = juce::jlimit (0.f, 1.f, juce::jmin (r, (float) i + 1.f) - juce::jmax (l, (float) i));   // how much of the item the pill covers
            const auto cell = juce::Rectangle<float> ((float) i * w, 0.f, w, h);
            g.saveState();
            const float s = 1.f + 0.06f * cover * (1.f - sq);
            g.addTransform (juce::AffineTransform::scale (s, s, cell.getCentreX(), cell.getCentreY()));
            g.setColour (P.onSurfaceVariant.interpolatedWith (selCol, cover));
            g.drawText (items[i], cell, juce::Justification::centred);
            g.restoreState();
        }
    }

    void mouseEnter (const juce::MouseEvent& e) override { setHover (itemAt (e.x)); }
    void mouseMove (const juce::MouseEvent& e) override { setHover (itemAt (e.x)); }
    void mouseExit (const juce::MouseEvent&) override { setHover (-1); }
    void mouseDown (const juce::MouseEvent&) override { pressed = true; wake(); }
    void mouseUp (const juce::MouseEvent& e) override
    {
        pressed = false;
        wake();
        if (! getLocalBounds().contains (e.getPosition())) return;
        select (itemAt (e.x));
    }

protected:
    SegmentedBase (juce::StringArray names, bool filled, float fontPx)
        : items (std::move (names)), filledTrack (filled), fontSize (fontPx)
    {
        setMouseCursor (juce::MouseCursor::PointingHandCursor);
    }

    virtual void select (int i) = 0;                  // the user picked item i
    void snapPill() { left.snap ((float) index); right.snap ((float) index + 1.f); press.snap (0.f); }

    int itemAt (int x) const
    {
        return juce::jlimit (0, juce::jmax (0, items.size() - 1), (int) ((float) x / ((float) juce::jmax (1, getWidth()) / (float) juce::jmax (1, items.size()))));
    }
    void setHover (int i)
    {
        if (i == hoverIdx) return;
        hoverIdx = i;
        if (i >= 0) hoverShown = i;
        wake();
    }

    juce::StringArray items;
    int index = 0;

private:
    bool stepAnimation (float dt) override
    {
        const float tl = (float) index, tr = (float) index + 1.f;
        const bool toRight = (float) index + 0.5f >= 0.5f * (left.x + right.x);
        // the edge that leads is stiff and lightly damped (runs ahead and bounces), the other one follows lazily
        constexpr float kLead = 640.f, cLead = 25.f, kTrail = 220.f, cTrail = 20.f;
        right.step (tr, toRight ? kLead : kTrail, toRight ? cLead : cTrail, dt);
        left.step  (tl, toRight ? kTrail : kLead, toRight ? cTrail : cLead, dt);
        const float pt = (pressed && animationsEnabled()) ? 1.f : 0.f;
        press.step (pt, 700.f, 34.f, dt);

        const float ht = hoverIdx >= 0 ? 1.f : 0.f;
        if (animationsEnabled()) hoverA += (ht - hoverA) * 0.18f; else hoverA = ht;
        const bool hoverBusy = std::abs (hoverA - ht) > 0.01f;
        if (! hoverBusy) hoverA = ht;

        return ! left.settled (tl) || ! right.settled (tr) || ! press.settled (pt) || hoverBusy;
    }

    bool filledTrack;
    float fontSize;
    bool pressed = false;
    int hoverIdx = -1, hoverShown = -1;
    float hoverA = 0.f;
    Spring left, right, press;
};

// Segmented selector that is not bound to a parameter (plain callback). Animated pill (see SegmentedBase).
class SegmentedChoice : public SegmentedBase
{
public:
    std::function<void (int)> onChange;

    explicit SegmentedChoice (juce::StringArray names) : SegmentedBase (std::move (names), false, 12.5f) { snapPill(); }

    // without animation and without a callback
    void setIndexImmediate (int i)
    {
        index = juce::jlimit (0, juce::jmax (0, items.size() - 1), i);
        snapPill();
        repaint();
    }
    void setIndex (int i, bool notify)
    {
        i = juce::jlimit (0, juce::jmax (0, items.size() - 1), i);
        if (i == index) return;
        index = i;
        wake();
        if (notify && onChange) onChange (index);
    }
private:
    void select (int i) override { setIndex (i, true); }
};

// ------------------------- Buttons -------------------------
class PillButton : public AnimatedBase
{
public:
    explicit PillButton (juce::String t) : text (std::move (t)) { setMouseCursor (juce::MouseCursor::PointingHandCursor); }
    std::function<void()> onClick;
    void paint (juce::Graphics& g) override
    {
        const auto& P = pal();
        const auto b = getLocalBounds().toFloat().reduced (4.f);
        g.saveState();
        g.addTransform (juce::AffineTransform::scale (scale.x, scale.x, b.getCentreX(), b.getCentreY()));
        g.setColour (P.primary.interpolatedWith (P.primary.brighter (0.15f), hoverMix));
        g.fillRoundedRectangle (b, b.getHeight() * 0.5f);
        g.setColour (P.onPrimary);
        g.setFont (font (13.5f, true));
        g.drawText (text, b, juce::Justification::centred);
        g.restoreState();
    }
    void mouseEnter (const juce::MouseEvent&) override { hover = true; wake(); }
    void mouseExit  (const juce::MouseEvent&) override { hover = false; pressed = false; wake(); }
    void mouseDown  (const juce::MouseEvent&) override { pressed = true; wake(); }
    void mouseUp (const juce::MouseEvent& e) override
    {
        const bool inside = getLocalBounds().contains (e.getPosition());
        pressed = false; wake();
        if (inside && onClick) onClick();
    }
private:
    bool stepAnimation (float dt) override
    {
        const float tg = anim (pressed ? 0.95f : (hover ? 1.06f : 1.f));
        scale.step (tg, 300.f, 16.f, dt);
        if (animationsEnabled()) hoverMix += ((hover ? 1.f : 0.f) - hoverMix) * 0.15f;
        else hoverMix = hover ? 1.f : 0.f;
        return ! scale.settled (tg) || std::abs (hoverMix - (hover ? 1.f : 0.f)) > 0.004f;
    }
    juce::String text;
    bool hover = false, pressed = false;
    float hoverMix = 0.f;
    Spring scale { 1.f, 0.f };
};

// Small tonal pill for card headers. flash() shows a short message on the button for a moment.
class TonalButton : public AnimatedBase
{
public:
    explicit TonalButton (juce::String t) : text (std::move (t)), shown (text)
    {
        setMouseCursor (juce::MouseCursor::PointingHandCursor);
    }
    std::function<void()> onClick;

    void flash (const juce::String& message, int ms = 1500)
    {
        shown = message; flashing = true; repaint();
        const int id = ++flashId;
        juce::Component::SafePointer<TonalButton> safe (this);
        juce::Timer::callAfterDelay (ms, [safe, id]
        {
            if (safe == nullptr || safe->flashId != id) return;
            safe->shown = safe->text; safe->flashing = false; safe->repaint();
        });
    }

    void paint (juce::Graphics& g) override
    {
        const auto& P = pal();
        const auto b = getLocalBounds().toFloat().reduced (2.f);
        g.saveState();
        g.addTransform (juce::AffineTransform::scale (scale.x, scale.x, b.getCentreX(), b.getCentreY()));
        const auto fill = flashing ? P.primaryContainer : P.containerHigh.interpolatedWith (P.primaryContainer, hoverMix);
        g.setColour (fill);
        g.fillRoundedRectangle (b, b.getHeight() * 0.5f);
        g.setColour (flashing ? P.onPrimaryContainer : P.onSurface.interpolatedWith (P.onPrimaryContainer, hoverMix));
        g.setFont (font (12.5f, true));
        g.drawText (shown, b.reduced (6.f, 0.f), juce::Justification::centred, true);
        g.restoreState();
    }
    void mouseEnter (const juce::MouseEvent&) override { hover = true; wake(); }
    void mouseExit  (const juce::MouseEvent&) override { hover = false; pressed = false; wake(); }
    void mouseDown  (const juce::MouseEvent&) override { pressed = true; wake(); }
    void mouseUp (const juce::MouseEvent& e) override
    {
        const bool inside = getLocalBounds().contains (e.getPosition());
        pressed = false; wake();
        if (inside && onClick) onClick();
    }
private:
    bool stepAnimation (float dt) override
    {
        const float tg = anim (pressed ? 0.94f : (hover ? 1.05f : 1.f));
        scale.step (tg, 300.f, 16.f, dt);
        if (animationsEnabled()) hoverMix += ((hover ? 1.f : 0.f) - hoverMix) * 0.15f;
        else hoverMix = hover ? 1.f : 0.f;
        return ! scale.settled (tg) || std::abs (hoverMix - (hover ? 1.f : 0.f)) > 0.004f;
    }
    juce::String text, shown;
    bool hover = false, pressed = false, flashing = false;
    int flashId = 0;
    float hoverMix = 0.f;
    Spring scale { 1.f, 0.f };
};

class ThemeButton : public AnimatedBase
{
public:
    enum class Icon { Theme, Options, Keyboard };
    explicit ThemeButton (Icon i = Icon::Theme) : icon (i) { setMouseCursor (juce::MouseCursor::PointingHandCursor); }
    std::function<void()> onClick;
    void setActive (bool a) { if (a != active) { active = a; repaint(); } }
    void paint (juce::Graphics& g) override
    {
        const auto& P = pal();
        const auto b = getLocalBounds().toFloat().reduced (4.f);
        const auto c = b.getCentre();
        g.saveState();
        g.addTransform (juce::AffineTransform::scale (scale.x, scale.x, c.x, c.y));
        const auto fill = (active && icon == Icon::Keyboard) ? P.primaryContainer : P.containerHigh;
        g.setColour (fill);
        g.fillEllipse (b);
        g.setColour ((active && icon == Icon::Keyboard) ? P.onPrimaryContainer : P.onSurface);
        if (icon == Icon::Keyboard)   // little piano
        {
            const auto r = juce::Rectangle<float> (c.x - 10.f, c.y - 6.5f, 20.f, 13.f);
            g.drawRoundedRectangle (r, 2.5f, 1.6f);
            for (int i = 1; i < 4; ++i) g.drawLine (r.getX() + 5.f * (float) i, r.getY() + 7.f, r.getX() + 5.f * (float) i, r.getBottom(), 1.2f);
            for (int i = 1; i < 4; ++i) g.fillRect (r.getX() + 5.f * (float) i - 1.5f, r.getY() + 1.f, 3.f, 7.5f);
        }
        else if (icon == Icon::Options)   // three sliders
        {
            const float dots[3] = { -3.f, 4.f, -1.f };
            for (int i = 0; i < 3; ++i)
            {
                const float y = c.y - 6.f + 6.f * (float) i;
                g.setColour (P.onSurface);
                g.fillRoundedRectangle (c.x - 8.f, y - 1.f, 16.f, 2.f, 1.f);
                g.setColour (P.primary);
                g.fillEllipse (c.x + dots[i] - 3.f, y - 3.f, 6.f, 6.f);
            }
        }
        else if (isDark())   // sun
        {
            g.fillEllipse (c.x - 5.f, c.y - 5.f, 10.f, 10.f);
            for (int i = 0; i < 8; ++i)
            {
                const float a = (float) i * juce::MathConstants<float>::pi / 4.f;
                g.drawLine (c.x + std::cos (a) * 8.f, c.y + std::sin (a) * 8.f, c.x + std::cos (a) * 10.5f, c.y + std::sin (a) * 10.5f, 2.f);
            }
        }
        else            // moon
        {
            g.fillEllipse (c.x - 8.f, c.y - 8.f, 16.f, 16.f);
            g.setColour (fill);
            g.fillEllipse (c.x - 1.f, c.y - 10.f, 14.f, 14.f);
        }
        g.restoreState();
    }
    void mouseEnter (const juce::MouseEvent&) override { hover = true; wake(); }
    void mouseExit  (const juce::MouseEvent&) override { hover = false; pressed = false; wake(); }
    void mouseDown  (const juce::MouseEvent&) override { pressed = true; wake(); }
    void mouseUp (const juce::MouseEvent& e) override
    {
        const bool inside = getLocalBounds().contains (e.getPosition());
        pressed = false; wake();
        if (inside && onClick) onClick();
    }
private:
    bool stepAnimation (float dt) override
    {
        const float tg = anim (pressed ? 0.92f : (hover ? 1.12f : 1.f));
        scale.step (tg, 300.f, 16.f, dt);
        return ! scale.settled (tg);
    }
    bool active = false;
    Icon icon;
    bool hover = false, pressed = false;
    Spring scale { 1.f, 0.f };
};
}
