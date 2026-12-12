// Input injection (synthesized mouse/keyboard/wheel) + clipboard priming. Split
// from embed-xul.cpp. See embed-xul.h.
#include "embed-xul.h"
#include "mozilla/dom/Selection.h"
#include "nsIContent.h"
#include "nsIRollupListener.h"

static bool HostWantsNewWindow() {
  return MAIN_THREAD_EM_ASM_INT({
           return (typeof Module !== 'undefined' &&
                   typeof Module['geckoOnNewWindow'] === 'function')
                      ? 1
                      : 0;
         }) != 0;
}

// Consume left-clicks on <a target=_blank|_new> and ask the host to open a
// window. Gecko has one docshell; it cannot host a second content window.
static bool MaybeHostBlankTarget(mozilla::PresShell* ps, int x, int y) {
  using namespace mozilla;
  if (!HostWantsNewWindow() || !ps) return false;
  int32_t a = AppUnitsPerCSSPixel();
  nsPoint rootPt(x * a, y * a);
  nsIContent* content = nullptr;
  if (nsIFrame* root = ps->GetRootFrame()) {
    if (nsIFrame* target =
            nsLayoutUtils::GetFrameForPoint(RelativeTo{root}, rootPt)) {
      content = target->GetContent();
    }
  }
  nsAutoCString spec;
  for (nsIContent* n = content; n; n = n->GetParent()) {
    if (!n->IsHTMLElement(nsGkAtoms::a)) continue;
    nsAutoString tgt;
    if (n->IsElement()) {
      n->AsElement()->GetAttr(kNameSpaceID_None, nsGkAtoms::target, tgt);
    }
    if (!(tgt.LowerCaseEqualsLiteral("_blank") ||
          tgt.LowerCaseEqualsLiteral("_new"))) {
      continue;
    }
    if (nsGenericHTMLElement* html = nsGenericHTMLElement::FromNode(n)) {
      if (nsCOMPtr<nsIURI> href = html->GetHrefURI()) {
        href->GetSpec(spec);
      }
    }
    if (spec.IsEmpty()) continue;
    MAIN_THREAD_EM_ASM(
        {
          if (typeof Module !== 'undefined' &&
              typeof Module['geckoOnNewWindow'] === 'function') {
            try {
              Module['geckoOnNewWindow'](
                  {url : UTF8ToString($0), features : ""});
            } catch (e) {
            }
          }
        },
        spec.get());
    return true;
  }
  return false;
}

static bool HostWantsContextMenu() {
  return MAIN_THREAD_EM_ASM_INT({
           return (typeof Module !== 'undefined' &&
                   typeof Module['geckoOnContextMenu'] === 'function')
                      ? 1
                      : 0;
         }) != 0;
}

void xul_rollup() {
  if (nsXULPopupManager* pm = nsXULPopupManager::GetInstance()) {
    nsIRollupListener::RollupOptions opts;
    opts.mCount = 0;
    pm->Rollup(opts, nullptr);
  }
}

static void JsonEsc(const nsACString& in, nsACString& out) {
  for (uint32_t i = 0; i < in.Length(); i++) {
    unsigned char c = static_cast<unsigned char>(in[i]);
    switch (c) {
      case '"':
        out.AppendLiteral("\\\"");
        break;
      case '\\':
        out.AppendLiteral("\\\\");
        break;
      case '\n':
        out.AppendLiteral("\\n");
        break;
      case '\r':
        out.AppendLiteral("\\r");
        break;
      case '\t':
        out.AppendLiteral("\\t");
        break;
      default:
        if (c < 0x20) {
          char buf[8];
          snprintf(buf, sizeof(buf), "\\u%04x", c);
          out.AppendASCII(buf);
        } else {
          out.Append(c);
        }
    }
  }
}

static void JsonStr(nsACString& json, const char* key, const nsACString& val) {
  json.AppendLiteral(",\"");
  json.AppendASCII(key);
  json.AppendLiteral("\":\"");
  JsonEsc(val, json);
  json.AppendLiteral("\"");
}

static void MaybeHostContextMenu(mozilla::PresShell* ps, int x, int y) {
  using namespace mozilla;
  if (!ps) return;

  // Page handlers run during SynthesizeMouseEvent. Read defaultPrevented from
  // a bubble-phase window listener installed just before dispatch (do_mouse).
  char* prevFlag = nullptr;
  RunChromeScript("window.__geckoCtxPrev?'1':'0'"_ns, &prevFlag);
  bool prevented = prevFlag && prevFlag[0] == '1';
  free(prevFlag);
  printf("xul: ctxmenu prevented=%d\n", (int)prevented);
  fflush(stdout);
  xul_rollup();
  // Still show the OS menu if content also handled it — better a double
  // menu than a silent right-click. (Content-drawn menus are rare.)

  nsAutoCString pageUrl;
  bool canBack = false, canForward = false;
  nsCOMPtr<nsIWebNavigation> nav = do_QueryInterface(g_docShell);
  if (nav) {
    nav->GetCanGoBack(&canBack);
    nav->GetCanGoForward(&canForward);
    nsCOMPtr<nsIURI> cur;
    if (NS_SUCCEEDED(nav->GetCurrentURI(getter_AddRefs(cur))) && cur) {
      cur->GetSpec(pageUrl);
    }
  }

  bool flLink = false, flImage = false, flMedia = false, flSel = false,
       flEdit = false;
  nsAutoCString linkUrl, linkText, imageUrl, imageAlt, mediaUrl, selText;

  int32_t a = AppUnitsPerCSSPixel();
  nsPoint rootPt(x * a, y * a);
  nsIContent* content = nullptr;
  if (nsIFrame* root = ps->GetRootFrame()) {
    if (nsIFrame* target =
            nsLayoutUtils::GetFrameForPoint(RelativeTo{root}, rootPt)) {
      content = target->GetContent();
    }
  }
  for (nsIContent* n = content; n; n = n->GetParent()) {
    if (n->IsHTMLElement(nsGkAtoms::a)) {
      if (nsGenericHTMLElement* html = nsGenericHTMLElement::FromNode(n)) {
        if (nsCOMPtr<nsIURI> href = html->GetHrefURI()) {
          href->GetSpec(linkUrl);
          flLink = !linkUrl.IsEmpty();
        }
      }
      if (linkText.IsEmpty()) {
        nsAutoString t;
        ErrorResult rv;
        n->GetTextContent(t, rv);
        rv.SuppressException();
        if (!t.IsEmpty()) {
          NS_ConvertUTF16toUTF8 u(t);
          if (u.Length() > 512) u.Truncate(512);
          linkText = u;
        }
      }
    }
    nsCOMPtr<nsIImageLoadingContent> img = do_QueryInterface(n);
    if (img) {
      nsCOMPtr<nsIURI> src;
      img->GetCurrentURI(getter_AddRefs(src));
      if (src) {
        src->GetSpec(imageUrl);
        flImage = !imageUrl.IsEmpty();
      }
      if (n->IsElement()) {
        nsAutoString alt;
        n->AsElement()->GetAttr(kNameSpaceID_None, nsGkAtoms::alt, alt);
        if (!alt.IsEmpty()) {
          NS_ConvertUTF16toUTF8 u(alt);
          if (u.Length() > 256) u.Truncate(256);
          imageAlt = u;
        }
      }
    }
    if (n->IsAnyOfHTMLElements(nsGkAtoms::video, nsGkAtoms::audio)) {
      nsAutoString src;
      if (n->IsElement()) {
        n->AsElement()->GetAttr(kNameSpaceID_None, nsGkAtoms::src, src);
      }
      if (!src.IsEmpty()) {
        NS_ConvertUTF16toUTF8 u(src);
        mediaUrl = u;
        flMedia = true;
      }
    }
    if (n->IsAnyOfHTMLElements(nsGkAtoms::input, nsGkAtoms::textarea) ||
        n->IsEditable()) {
      flEdit = true;
    }
  }

  nsCOMPtr<mozIDOMWindowProxy> winProxy = do_GetInterface(g_docShell);
  nsPIDOMWindowOuter* outer =
      winProxy ? nsPIDOMWindowOuter::From(winProxy) : nullptr;
  if (outer) {
    RefPtr<dom::Selection> sel = outer->GetSelection();
    if (sel && !sel->IsCollapsed()) {
      nsAutoString t;
      sel->Stringify(t);
      if (!t.IsEmpty()) {
        NS_ConvertUTF16toUTF8 u(t);
        if (u.Length() > 4096) u.Truncate(4096);
        selText = u;
        flSel = true;
      }
    }
  }

  nsCString json;
  json.AssignLiteral("{\"x\":");
  json.AppendInt(x);
  json.AppendLiteral(",\"y\":");
  json.AppendInt(y);
  json.AppendLiteral(",\"canBack\":");
  json.AppendASCII(canBack ? "true" : "false");
  json.AppendLiteral(",\"canForward\":");
  json.AppendASCII(canForward ? "true" : "false");
  json.AppendLiteral(",\"flags\":{");
  bool comma = false;
  auto addFlag = [&](const char* k, bool v) {
    if (!v) return;
    if (comma) json.Append(',');
    comma = true;
    json.Append('"');
    json.AppendASCII(k);
    json.AppendLiteral("\":true");
  };
  addFlag("link", flLink);
  addFlag("image", flImage);
  addFlag("media", flMedia);
  addFlag("selection", flSel);
  addFlag("editable", flEdit);
  json.Append('}');
  JsonStr(json, "pageUrl", pageUrl);
  if (flLink) JsonStr(json, "linkUrl", linkUrl);
  if (flLink && !linkText.IsEmpty()) JsonStr(json, "linkText", linkText);
  if (flImage) JsonStr(json, "imageUrl", imageUrl);
  if (flImage && !imageAlt.IsEmpty()) JsonStr(json, "imageAlt", imageAlt);
  if (flMedia) JsonStr(json, "mediaUrl", mediaUrl);
  if (flSel) JsonStr(json, "selectionText", selText);
  json.Append('}');
  printf("xul: ctxmenu json=%s\n", json.get());
  fflush(stdout);

  MAIN_THREAD_EM_ASM(
      {
        var s = UTF8ToString($0);
        console.log('[embed] ctxmenu ' + s);
        if (typeof Module !== 'undefined' &&
            typeof Module['geckoOnContextMenu'] === 'function') {
          try {
            Module['geckoOnContextMenu'](JSON.parse(s));
          } catch (e) {
            console.log('[embed] ctxmenu parse fail ' + e);
          }
        } else {
          console.log('[embed] no geckoOnContextMenu');
        }
      },
      json.get());
}

// Popup widgets belong to their own chrome document. Dispatch to that widget
// (and its PresShell), not the content widget underneath the host popup canvas.
static nsMenuPopupFrame* PopupAt(const mozilla::LayoutDeviceIntPoint& point) {
  if (nsXULPopupManager* manager = nsXULPopupManager::GetInstance()) {
    nsTArray<nsMenuPopupFrame*> popups;
    manager->GetVisiblePopups(popups);
    for (auto* popup : popups) {
      if (popup && popup->GetWidget() && popup->CalcWidgetBounds().Contains(point))
        return popup;
    }
  }
  return nullptr;
}

// Synthesize a mouse event (evType: 0 move, 1 down, 2 up) at CSS px (x,y) and
// dispatch it through the full event path (hit-testing, focus, click synthesis).
void do_mouse(int evType, int x, int y, int button, int clickCount,
                     int buttons, int modifiers) {
  using namespace mozilla;
  if (!g_docShell) return;
  PresShell* ps = g_docShell->GetPresShell();
  if (!ps) return;
  nsPresContext* pc = ps->GetPresContext();
  nsPoint offset;
  nsIWidget* widget = nsContentUtils::GetWidget(ps, &offset);
  if (!widget || !pc) return;

  LayoutDeviceIntPoint ref =
      nsContentUtils::ToWidgetPoint(CSSPoint(x, y), offset, pc);
  const LayoutDeviceIntPoint screenPoint = ref + widget->WidgetToScreenOffset();
  nsMenuPopupFrame* inputPopup = PopupAt(screenPoint);

  // Outside-click rollup: native widgets roll popups up when you click off them
  // (the widget's rollup listener); the headless widget never delivers that, so do
  // it here. On a mousedown outside every open popup, roll them all up and consume
  // the click so it doesn't also fall through to content -- matching native menu
  // behavior. Clicks inside a popup fall through (menu item activation).
  if (evType == 1) {
    if (nsXULPopupManager* pm = nsXULPopupManager::GetInstance()) {
      nsTArray<nsMenuPopupFrame*> popups;
      pm->GetVisiblePopups(popups);
      if (!popups.IsEmpty()) {
        if (!inputPopup) {
          nsIRollupListener::RollupOptions opts;
          opts.mCount = 0;  // close all open popups
          pm->Rollup(opts, nullptr);
          return;  // consume the dismissing click
        }
      }
    }
    if (!inputPopup && button == 0 && MaybeHostBlankTarget(ps, x, y)) return;
  }

  const bool popupInput = inputPopup != nullptr;
  if (inputPopup) {
    ps = inputPopup->PresShell();
    widget = inputPopup->GetWidget();
    // Standalone PuppetWidgets have no BrowserChild to supply screen offsets.
    // The popup frame owns the positioned bounds that we also publish to hosts.
    ref = screenPoint - inputPopup->CalcWidgetBounds().TopLeft();
  }
  if (getenv("GECKO_SELECT_DEBUG")) {
    printf("[embed-select] mouse type=%d screen=%d,%d popup=%d local=%d,%d\n",
           evType, screenPoint.x, screenPoint.y, popupInput, ref.x, ref.y);
    fflush(stdout);
  }
  // evType: 0=mousemove 1=mousedown 2=mouseup 3=contextmenu. A synthesized right
  // mousedown/up doesn't generate eContextMenu in this headless build, so the JS
  // side sends an explicit contextmenu event (button 2) to open context menus.
  const char* typeStr =
      evType == 1 ? "mousedown"
                  : (evType == 2 ? "mouseup"
                                 : (evType == 3 ? "contextmenu" : "mousemove"));
  nsAutoString type;
  type.AssignASCII(typeStr);

  if (!popupInput && evType == 3 && HostWantsContextMenu()) {
    RunChromeScript(
        "window.__geckoCtxPrev=false;"
        "window.addEventListener('contextmenu',function(e){"
        "window.__geckoCtxPrev=!!e.defaultPrevented;},{once:true});"_ns);
  }

  dom::SynthesizeMouseEventData data;
  data.mButton = button;
  data.mModifiers = modifiers;
  data.mInputSource = 1;  // MouseEvent.MOZ_SOURCE_MOUSE
  if (buttons >= 0) data.mButtons.Construct(buttons);
  if (clickCount > 0) data.mClickCount.Construct(clickCount);
  dom::SynthesizeMouseEventOptions options;  // defaults are fine
  dom::Optional<OwningNonNull<dom::VoidFunction>> noCallback;

  auto rv = nsContentUtils::SynthesizeMouseEvent(ps, widget, type, ref, data,
                                                 options, noCallback);
  (void)rv;

  if (!popupInput && evType == 3) {
    MaybeHostContextMenu(ps, x, y);
  }

  // Capture the cursor the content specifies under the pointer so the host page
  // can mirror it (cursor: pointer over links, text over inputs, resize handles,
  // etc.). This is what EventStateManager::UpdateCursor feeds the widget; we read
  // it back from the frame since the windowless widget's SetCursor is a no-op.
  if (g_cmd && !popupInput) {
    int32_t a = AppUnitsPerCSSPixel();
    nsPoint rootPt(x * a, y * a);
    int kind = (int)StyleCursorKind::Auto;
    if (nsIFrame* root = ps->GetRootFrame()) {
      if (nsIFrame* target =
              nsLayoutUtils::GetFrameForPoint(RelativeTo{root}, rootPt)) {
        nsPoint framePt = rootPt - target->GetOffsetTo(root);
        kind = (int)target->GetCursor(framePt).mCursor;
      }
    }
    g_cmd->cursor = kind;
  }
}

// Synthesize a wheel (scroll) event at CSS px (x,y) with pixel deltas, mirroring
// the tested EventUtils.synthesizeWheel path.
void do_wheel(int x, int y, double dx, double dy, int modifiers) {
  using namespace mozilla;
  if (!g_docShell) return;
  PresShell* ps = g_docShell->GetPresShell();
  if (!ps) return;
  nsPresContext* pc = ps->GetPresContext();
  nsPoint offset;
  nsIWidget* widget = nsContentUtils::GetWidget(ps, &offset);
  if (!widget || !pc) return;

  const LayoutDeviceIntPoint screenPoint =
      nsContentUtils::ToWidgetPoint(CSSPoint(x, y), offset, pc) +
      widget->WidgetToScreenOffset();
  if (nsMenuPopupFrame* popup = PopupAt(screenPoint)) {
    widget = popup->GetWidget();
    WidgetWheelEvent event(true, eWheel, widget);
    event.mModifiers = nsContentUtils::GetWidgetModifiers(modifiers);
    event.mDeltaX = dx;
    event.mDeltaY = dy;
    event.mDeltaMode = 0;
    event.mRefPoint = screenPoint - popup->CalcWidgetBounds().TopLeft();
    widget->DispatchEvent(&event);
    return;  // a popup wheel must not scroll the underlying content document
  }

  ScrollContainerFrame* sf = ps->GetRootScrollContainerFrame();
  nsPoint before = sf ? sf->GetScrollPosition() : nsPoint();

  WidgetWheelEvent ev(true, eWheel, widget);
  ev.mModifiers = nsContentUtils::GetWidgetModifiers(modifiers);
  ev.mDeltaX = dx;
  ev.mDeltaY = dy;
  ev.mDeltaZ = 0.0;
  // Always pixel mode: the JS side normalizes DOM_DELTA_LINE/PAGE wheel deltas to
  // CSS pixels before forwarding (js/index.ts wheelPixels), since only a pixel
  // delta crosses the command struct.
  ev.mDeltaMode = 0;  // WheelEvent.DOM_DELTA_PIXEL
  ev.mLineOrPageDeltaX = dx > 0 ? (int32_t)std::floor(dx) : (int32_t)std::ceil(dx);
  ev.mLineOrPageDeltaY = dy > 0 ? (int32_t)std::floor(dy) : (int32_t)std::ceil(dy);
  ev.mRefPoint = nsContentUtils::ToWidgetPoint(CSSPoint(x, y), offset, pc);

  // With APZ enabled (GPU mode), route the wheel through the APZ input bridge so the
  // scroll is handled ASYNCHRONOUSLY on the compositor (async scroll transform sampled
  // per composite) instead of a synchronous main-thread display-list rebuild. APZ owns
  // applying the scroll, so do NOT also scroll the root frame ourselves.
  static bool s_apzLogged = false;
  if (!s_apzLogged) {
    s_apzLogged = true;
    printf("do_wheel: widget AsyncPanZoomEnabled=%d\n", widget->AsyncPanZoomEnabled());
    fflush(stdout);
  }
  if (widget->AsyncPanZoomEnabled()) {
    nsIWidget::ContentAndAPZEventStatus st = widget->DispatchInputEvent(&ev);
    static int s_apzResN = 0;
    if (s_apzResN < 5) {
      s_apzResN++;
      printf("APZ-DIAG do_wheel result: apzStatus=%d contentStatus=%d\n",
             (int)st.mApzStatus, (int)st.mContentStatus);
      fflush(stdout);
    }
    return;
  }

  // Non-APZ (software) path: the dispatched wheel event is "consumed" by the event
  // manager (eConsumeNoDefault) but the scroll isn't applied for network-loaded
  // documents (wisp). If the root scroll frame's position didn't move and content
  // didn't preventDefault (e.g. a custom scroller / map), apply the scroll to the
  // root scroll frame ourselves.
  //
  // ScrollMode::Instant, not Smooth: Smooth animates over refresh-driver ticks on
  // the compositor, and in headless software rendering nothing drives that
  // animation, so a Smooth fallback never visibly moves (measured: zero motion on
  // http(s) documents even with large deltas). Instant applies the scroll now.
  widget->DispatchEvent(&ev);

  static int s_scrollDiag = 0;
  if (s_scrollDiag < 10) {
    s_scrollDiag++;
    // Diagnose why the fallback does or doesn't fire for a given document type:
    // sf missing -> wrong presShell; prevented -> content handled it;
    // scrolled<=port -> the doc has no vertical overflow (print-like view).
    // GetScrolledRect() is the scrolled CONTENT rect (what "scrollable rect" means
    // here); ScrollContainerFrame has no GetScrollableRect -- that name only exists
    // on APZ's FrameMetrics, which is not what this main-thread path has.
    printf("do_wheel: sf=%p prevented=%d rootMoved=%d scrolledH=%d portH=%d\n",
           (void*)sf, ev.DefaultPrevented() ? 1 : 0,
           !sf || sf->GetScrollPosition() == before
               ? 0
               : 1,
           sf ? sf->GetScrolledRect().Height() : -1,
           sf ? sf->GetScrollPortRect().Height() : -1);
    fflush(stdout);
  }
  // GetScrollRange().height is the documented "can this be scrolled vertically"
  // test (nonzero iff scrolled content exceeds the scroll port; it is exactly
  // max(GetScrolledRect().height - scrollPort.height, 0) in the engine).
  if (sf && sf->GetScrollPosition() == before && !ev.DefaultPrevented() &&
      sf->GetScrollRange().height > 0) {
    sf->ScrollToCSSPixels(
        CSSPoint::FromAppUnits(before) + CSSPoint((float)dx, (float)dy),
        ScrollMode::Instant);
  }
}

// Build + dispatch one keyboard event of the given message through the widget.
static void dispatch_key(nsIWidget* widget, mozilla::EventMessage msg,
                         const nsAString& key, int keyCode, int charCode,
                         int modifiers) {
  using namespace mozilla;
  WidgetKeyboardEvent ev(true, msg, widget);
  KeyNameIndex kni = WidgetKeyboardEvent::GetKeyNameIndex(key);
  ev.mKeyNameIndex = kni;
  if (kni == KEY_NAME_INDEX_USE_STRING) ev.mKeyValue = key;
  ev.mCodeNameIndex = CODE_NAME_INDEX_UNKNOWN;
  ev.mModifiers = nsContentUtils::GetWidgetModifiers(modifiers);
  if (msg == eKeyPress && charCode) {
    // Printable keypress: mCharCode gates text insertion (IsInputtingText),
    // mKeyValue carries the inserted string; DOM keyCode is 0 for printables.
    ev.mCharCode = charCode;
    ev.mKeyCode = 0;
  } else {
    ev.mKeyCode = keyCode ? keyCode
                          : (kni != KEY_NAME_INDEX_USE_STRING
                                 ? WidgetKeyboardEvent::
                                       ComputeKeyCodeFromKeyNameIndex(kni)
                                 : 0);
  }
  widget->DispatchEvent(&ev);
}

// Synthesize a keyboard event (evType: 0 keydown, 1 keyup). On keydown, also
// dispatch a keypress for non-modifier keys (matching DOM ordering), which is
// what drives text insertion + editor commands.
void do_key(int evType, const char* keyUtf8, int keyCode, int charCode,
                   int modifiers) {
  using namespace mozilla;
  if (!g_docShell) return;
  PresShell* ps = g_docShell->GetPresShell();
  if (!ps) return;
  nsPoint offset;
  nsIWidget* widget = nsContentUtils::GetWidget(ps, &offset);
  if (!widget) return;

  if (nsXULPopupManager* manager = nsXULPopupManager::GetInstance()) {
    nsTArray<nsMenuPopupFrame*> popups;
    manager->GetVisiblePopups(popups);
    if (!popups.IsEmpty() && popups[0] && popups[0]->GetWidget())
      widget = popups[0]->GetWidget();
  }
  if (getenv("GECKO_SELECT_DEBUG")) {
    printf("[embed-select] key type=%d name=%s code=%d char=%d\n",
           evType, keyUtf8, keyCode, charCode);
    fflush(stdout);
  }

  NS_ConvertUTF8toUTF16 key(keyUtf8);
  KeyNameIndex kni = WidgetKeyboardEvent::GetKeyNameIndex(key);
  bool isModifierKey = WidgetKeyboardEvent::GetModifierForKeyName(kni) !=
                       MODIFIER_NONE;
  if (evType == 0) {
    dispatch_key(widget, eKeyDown, key, keyCode, 0, modifiers);
    if (!isModifierKey) {
      dispatch_key(widget, eKeyPress, key, keyCode, charCode, modifiers);
    }
  } else {
    dispatch_key(widget, eKeyUp, key, keyCode, 0, modifiers);
  }
}

// Store UTF-8 text on the global clipboard via the normal nsIClipboard path (the
// headless clipboard). Used to prime the clipboard from the system clipboard
// (navigator.clipboard) just before a native paste; see OP 9 / pasteThenKey in the
// JS loader. HeadlessClipboard::SetNativeClipboardData also mirrors back out to
// navigator.clipboard, which for a paste is the same text -- harmless.
bool set_clipboard_text(const char* utf8) {
  using namespace mozilla;
  if (!utf8) return false;
  nsCOMPtr<nsIClipboard> clipboard =
      do_GetService("@mozilla.org/widget/clipboard;1");
  if (!clipboard) return false;
  nsCOMPtr<nsITransferable> trans =
      do_CreateInstance("@mozilla.org/widget/transferable;1");
  if (!trans) return false;
  trans->Init(nullptr);
  trans->AddDataFlavor(kTextMime);
  nsCOMPtr<nsISupportsString> data =
      do_CreateInstance("@mozilla.org/supports-string;1");
  if (!data) return false;
  data->SetData(NS_ConvertUTF8toUTF16(utf8));
  trans->SetTransferData(kTextMime, ToSupports(data));
  return NS_SUCCEEDED(
      clipboard->SetData(trans, nullptr, nsIClipboard::kGlobalClipboard, nullptr));
}

// ---- Inline IME composition (OP_IME) & caret/candidate rect reporting ----

namespace {

struct ImeSnapshot {
  int32_t editableKind = gecko_embed::IME_EDITABLE_NONE;
  bool composing = false;
  bool caretValid = false;
  float caretX = 0.0f;
  float caretY = 0.0f;
  float caretW = 0.0f;
  float caretH = 0.0f;
};

static uint32_t g_activeCompUtf16Len = 0;
static bool g_hasLastImeSnap = false;
static ImeSnapshot g_lastImeSnap;
static bool g_imeRefreshPending = false;

static bool ImeSnapshotsClose(const ImeSnapshot& a, const ImeSnapshot& b) {
  if (a.editableKind != b.editableKind || a.composing != b.composing ||
      a.caretValid != b.caretValid) {
    return false;
  }
  if (!a.caretValid) return true;
  constexpr float kEps = 0.25f;
  return fabsf(a.caretX - b.caretX) <= kEps &&
         fabsf(a.caretY - b.caretY) <= kEps &&
         fabsf(a.caretW - b.caretW) <= kEps &&
         fabsf(a.caretH - b.caretH) <= kEps;
}

static nsIWidget* ResolveImeWidget(mozilla::PresShell** aOutPresShell = nullptr) {
  using namespace mozilla;
  if (aOutPresShell) *aOutPresShell = nullptr;
  if (!g_docShell) return nullptr;
  PresShell* ps = g_docShell->GetPresShell();
  if (aOutPresShell) *aOutPresShell = ps;
  if (!ps) return nullptr;

  if (nsXULPopupManager* manager = nsXULPopupManager::GetInstance()) {
    nsTArray<nsMenuPopupFrame*> popups;
    manager->GetVisiblePopups(popups);
    if (!popups.IsEmpty() && popups[0] && popups[0]->GetWidget()) {
      if (aOutPresShell) *aOutPresShell = popups[0]->PresShell();
      return popups[0]->GetWidget();
    }
  }
  if (nsPresContext* pc = ps->GetPresContext()) {
    if (nsIWidget* textWidget = pc->GetTextInputHandlingWidget()) {
      return textWidget;
    }
  }
  nsPoint offset;
  return nsContentUtils::GetWidget(ps, &offset);
}

static void PublishImeStateToHost(const ImeSnapshot& snap, const char* request) {
  if (g_cmd) {
    g_cmd->imeEditable = snap.editableKind;
    g_cmd->imeComposing = snap.composing ? 1 : 0;
    g_cmd->caretValid = snap.caretValid ? 1 : 0;
    g_cmd->caretX = snap.caretX;
    g_cmd->caretY = snap.caretY;
    g_cmd->caretW = snap.caretW;
    g_cmd->caretH = snap.caretH;
  }
  const bool hasReq = request && *request;
  if (!hasReq && g_hasLastImeSnap && ImeSnapshotsClose(snap, g_lastImeSnap)) {
    return;
  }
  g_lastImeSnap = snap;
  g_hasLastImeSnap = true;
  MAIN_THREAD_EM_ASM(
      {
        if (typeof Module !== 'undefined' &&
            typeof Module['geckoOnImeState'] === 'function') {
          try {
            var req = UTF8ToString($7);
            var rect = null;
            if ($2) {
              rect = {};
              rect.x = $3;
              rect.y = $4;
              rect.width = $5;
              rect.height = $6;
            }
            var payload = {};
            payload.editable = $0 !== 0;
            payload.editableKind =
                $0 === 2 ? 'password' : ($0 === 1 ? 'text' : 'none');
            payload.composing = $1 !== 0;
            payload.rect = rect;
            if (req) payload.request = req;
            Module['geckoOnImeState'](payload);
          } catch (e) {
          }
        }
      },
      (int)snap.editableKind, snap.composing ? 1 : 0, snap.caretValid ? 1 : 0,
      (double)snap.caretX, (double)snap.caretY, (double)snap.caretW,
      (double)snap.caretH, hasReq ? request : "");
}

static ImeSnapshot QueryImeSnapshot() {
  using namespace mozilla;
  using namespace mozilla::widget;
  ImeSnapshot snap;
  PresShell* ps = nullptr;
  nsIWidget* widget = ResolveImeWidget(&ps);
  if (!widget || !ps) return snap;

  InputContext ctx = widget->GetInputContext();
  if (ctx.mIMEState.mEnabled == IMEEnabled::Enabled) {
    snap.editableKind = gecko_embed::IME_EDITABLE_TEXT;
  } else if (ctx.mIMEState.mEnabled == IMEEnabled::Password) {
    snap.editableKind = gecko_embed::IME_EDITABLE_PASSWORD;
  } else {
    snap.editableKind = gecko_embed::IME_EDITABLE_NONE;
  }

  RefPtr<TextEventDispatcher> dispatcher = widget->GetTextEventDispatcher();
  snap.composing = dispatcher && dispatcher->IsComposing();
  if (!snap.composing) {
    g_activeCompUtf16Len = 0;
  }

  if (snap.editableKind == gecko_embed::IME_EDITABLE_NONE && !snap.composing) {
    return snap;
  }

  LayoutDeviceIntRect devRect;
  bool gotRect = false;

  if (snap.composing) {
    WidgetQueryContentEvent queryText(true, eQueryTextRect, widget);
    WidgetQueryContentEvent::Options opts;
    opts.mRelativeToInsertionPoint = true;
    uint32_t queryLen = g_activeCompUtf16Len > 0 ? g_activeCompUtf16Len : 1;
    queryText.InitForQueryTextRect(0, queryLen, opts);
    widget->DispatchEvent(&queryText);
    if (queryText.Succeeded() && queryText.mReply.isSome()) {
      devRect = queryText.mReply->mRect;
      gotRect = true;
    }
  }

  if (!gotRect) {
    WidgetQueryContentEvent queryCaret(true, eQueryCaretRect, widget);
    WidgetQueryContentEvent::Options opts;
    opts.mRelativeToInsertionPoint = true;
    queryCaret.InitForQueryCaretRect(0, opts);
    widget->DispatchEvent(&queryCaret);
    if (queryCaret.Succeeded() && queryCaret.mReply.isSome()) {
      devRect = queryCaret.mReply->mRect;
      gotRect = true;
    }
  }

  if (!gotRect) {
    WidgetQueryContentEvent queryEditor(true, eQueryEditorRect, widget);
    widget->DispatchEvent(&queryEditor);
    if (queryEditor.Succeeded() && queryEditor.mReply.isSome()) {
      devRect = queryEditor.mReply->mRect;
      gotRect = true;
    }
  }

  if (gotRect) {
    double devScale = 1.0;
    if (nsPresContext* pc = ps->GetPresContext()) {
      int32_t appPerDev = pc->AppUnitsPerDevPixel();
      if (appPerDev > 0) {
        devScale = (double)AppUnitsPerCSSPixel() / (double)appPerDev;
      }
    }
    snap.caretValid = true;
    snap.caretX = (float)((double)devRect.x / devScale);
    snap.caretY = (float)((double)devRect.y / devScale);
    snap.caretW = (float)((double)devRect.width / devScale);
    snap.caretH = (float)((double)devRect.height / devScale);
  }
  return snap;
}

static void ScheduleImeRefresh() {
  if (g_imeRefreshPending) return;
  g_imeRefreshPending = true;
  if (NS_FAILED(NS_DispatchToCurrentThread(
          NS_NewRunnableFunction("EmbedImeRefresh", []() {
            g_imeRefreshPending = false;
            refresh_ime_state(true);
          })))) {
    g_imeRefreshPending = false;
  }
}

using mozilla::widget::IMENotification;
using mozilla::widget::IMENotificationRequest;
using mozilla::widget::IMENotificationRequests;
using mozilla::widget::TextEventDispatcher;
using mozilla::widget::TextEventDispatcherListener;

class EmbedTextEventDispatcherListener final
    : public TextEventDispatcherListener {
 public:
  NS_DECL_ISUPPORTS

  NS_IMETHOD NotifyIME(TextEventDispatcher* aDispatcher,
                       const IMENotification& aNotification) override {
    using namespace mozilla;
    using namespace mozilla::widget;
    switch (aNotification.mMessage) {
      case REQUEST_TO_COMMIT_COMPOSITION:
      case REQUEST_TO_CANCEL_COMPOSITION: {
        bool isCommit =
            (aNotification.mMessage == REQUEST_TO_COMMIT_COMPOSITION);
        if (aDispatcher && aDispatcher->IsComposing()) {
          nsEventStatus status = nsEventStatus_eIgnore;
          if (isCommit) {
            aDispatcher->CommitComposition(status, nullptr);
          } else {
            aDispatcher->CommitComposition(status, &EmptyString());
          }
          g_activeCompUtf16Len = 0;
        }
        ImeSnapshot snap = QueryImeSnapshot();
        PublishImeStateToHost(snap, isCommit ? "commit" : "cancel");
        return NS_OK;
      }
      case NOTIFY_IME_OF_FOCUS:
      case NOTIFY_IME_OF_BLUR:
      case NOTIFY_IME_OF_SELECTION_CHANGE:
      case NOTIFY_IME_OF_POSITION_CHANGE:
      case NOTIFY_IME_OF_TEXT_CHANGE:
      case NOTIFY_IME_OF_COMPOSITION_EVENT_HANDLED:
        ScheduleImeRefresh();
        return NS_OK;
      default:
        return NS_ERROR_NOT_IMPLEMENTED;
    }
  }

  NS_IMETHOD_(IMENotificationRequests) GetIMENotificationRequests() override {
    return IMENotificationRequests(IMENotificationRequest::TextChange,
                                   IMENotificationRequest::PositionChange);
  }

  NS_IMETHOD_(void) OnRemovedFrom(TextEventDispatcher*) override {}

  NS_IMETHOD_(void)
  WillDispatchKeyboardEvent(TextEventDispatcher*, mozilla::WidgetKeyboardEvent&,
                            uint32_t, void*) override {}

 private:
  ~EmbedTextEventDispatcherListener() = default;
};

NS_IMPL_ISUPPORTS(EmbedTextEventDispatcherListener, TextEventDispatcherListener,
                  nsISupportsWeakReference)

static EmbedTextEventDispatcherListener* EnsureImeListener() {
  static EmbedTextEventDispatcherListener* sListener = nullptr;
  if (!sListener) {
    sListener = new EmbedTextEventDispatcherListener();
    NS_ADDREF(sListener);  // process-lifetime singleton (held weakly by dispatcher)
  }
  return sListener;
}

static mozilla::TextRangeType MapClauseType(gecko_embed::ImeClauseType t) {
  using mozilla::TextRangeType;
  switch (t) {
    case gecko_embed::IME_CLAUSE_CARET:
      return TextRangeType::eCaret;
    case gecko_embed::IME_CLAUSE_RAW:
      return TextRangeType::eRawClause;
    case gecko_embed::IME_CLAUSE_SELECTED_RAW:
      return TextRangeType::eSelectedRawClause;
    case gecko_embed::IME_CLAUSE_CONVERTED:
      return TextRangeType::eConvertedClause;
    case gecko_embed::IME_CLAUSE_SELECTED_CONVERTED:
      return TextRangeType::eSelectedClause;
  }
  return TextRangeType::eRawClause;
}

}  // namespace

void attach_ime_listener() {
  using namespace mozilla::widget;
  nsIWidget* widget = ResolveImeWidget();
  if (!widget) return;
  RefPtr<TextEventDispatcher> dispatcher = widget->GetTextEventDispatcher();
  if (!dispatcher) return;
  (void)dispatcher->BeginInputTransaction(EnsureImeListener());
}

void refresh_ime_state(bool notifyHost) {
  ImeSnapshot snap = QueryImeSnapshot();
  if (notifyHost) {
    PublishImeStateToHost(snap, nullptr);
  } else if (g_cmd) {
    g_cmd->imeEditable = snap.editableKind;
    g_cmd->imeComposing = snap.composing ? 1 : 0;
    g_cmd->caretValid = snap.caretValid ? 1 : 0;
    g_cmd->caretX = snap.caretX;
    g_cmd->caretY = snap.caretY;
    g_cmd->caretW = snap.caretW;
    g_cmd->caretH = snap.caretH;
  }
}

bool do_ime(int action, const uint8_t* payload, int32_t payloadLen) {
  using namespace mozilla;
  using namespace mozilla::widget;
  if (payloadLen < 0 || payloadLen > gecko_embed::kUrlCapacity) return false;

  gecko_embed::DecodedImePayload dec;
  if (!gecko_embed::decode_ime_payload(
          payload, static_cast<size_t>(payloadLen), &dec)) {
    return false;
  }

  if (action == gecko_embed::IME_ACTION_QUERY_RECT) {
    refresh_ime_state(true);
    return true;
  }

  nsIWidget* widget = ResolveImeWidget();
  if (!widget) return false;
  RefPtr<TextEventDispatcher> dispatcher = widget->GetTextEventDispatcher();
  if (!dispatcher) return false;
  nsresult rv = dispatcher->BeginInputTransaction(EnsureImeListener());
  if (NS_FAILED(rv) && rv != NS_ERROR_ALREADY_INITIALIZED) {
    return false;
  }

  nsEventStatus status = nsEventStatus_eIgnore;
  switch (action) {
    case gecko_embed::IME_ACTION_START: {
      if (!dispatcher->IsComposing()) {
        rv = dispatcher->StartComposition(status);
        g_activeCompUtf16Len = 0;
        if (NS_FAILED(rv)) return false;
      }
      break;
    }
    case gecko_embed::IME_ACTION_UPDATE: {
      NS_ConvertUTF8toUTF16 text16(
          reinterpret_cast<const char*>(dec.textUtf8 ? dec.textUtf8 : (const uint8_t*)""),
          dec.textByteLen);
      bool hasCaret = false;
      uint32_t caretOffset = 0;
      auto normalized = gecko_embed::normalize_ime_clauses(
          dec.clauses, text16.Length(), dec.hasCaret, dec.caretOffset,
          &hasCaret, &caretOffset);
      RefPtr<TextRangeArray> ranges = new TextRangeArray();
      for (const auto& clause : normalized) {
        TextRange r;
        r.mStartOffset = clause.start;
        r.mEndOffset = clause.end;
        r.mRangeType = MapClauseType(clause.type);
        ranges->AppendElement(r);
      }
      if (hasCaret) {
        TextRange caretRange;
        caretRange.mStartOffset = caretOffset;
        caretRange.mEndOffset = caretOffset;
        caretRange.mRangeType = TextRangeType::eCaret;
        ranges->AppendElement(caretRange);
      }
      rv = dispatcher->SetPendingComposition(
          text16, ranges->IsEmpty() ? nullptr : ranges.get());
      if (NS_FAILED(rv)) return false;
      rv = dispatcher->FlushPendingComposition(status);
      if (NS_FAILED(rv)) return false;
      g_activeCompUtf16Len = text16.Length();
      break;
    }
    case gecko_embed::IME_ACTION_COMMIT: {
      NS_ConvertUTF8toUTF16 text16(
          reinterpret_cast<const char*>(dec.textUtf8 ? dec.textUtf8 : (const uint8_t*)""),
          dec.textByteLen);
      if (!dispatcher->IsComposing() && text16.IsEmpty()) {
        g_activeCompUtf16Len = 0;
        break;
      }
      rv = dispatcher->CommitComposition(status, &text16);
      g_activeCompUtf16Len = 0;
      if (NS_FAILED(rv)) return false;
      break;
    }
    case gecko_embed::IME_ACTION_COMMIT_AS_IS: {
      if (dispatcher->IsComposing()) {
        rv = dispatcher->CommitComposition(status, nullptr);
        g_activeCompUtf16Len = 0;
        if (NS_FAILED(rv)) return false;
      }
      break;
    }
    case gecko_embed::IME_ACTION_CANCEL: {
      if (dispatcher->IsComposing()) {
        rv = dispatcher->CommitComposition(status, &EmptyString());
        g_activeCompUtf16Len = 0;
        if (NS_FAILED(rv)) return false;
      }
      break;
    }
    default:
      return false;
  }

  PumpEvents();
  refresh_ime_state(true);
  return true;
}
