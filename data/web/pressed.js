// The pressed state for touch buttons. While a finger is down on an element that matches the selector,
// the element has the class "pressed"; a release, a finger that leaves it or a touch that turns into a
// scroll takes it off and puts "press-out" on for the way back. The engine sends the GamePad's touch as
// mouse events, so touch events and mouse events both feed it. Only the one element's classes change.
(function (root) {
    "use strict";
    var OUT_MS = 140, SLOP = 10;
    // install(selector, gate, host): gate() says whether presses count right now (a layout check), and host(el)
    // may name the element that shows the press when it isn't the matched one (a row around its button). Both may be omitted.
    function install(selector, gate, host, doc) {
        doc = doc || root.document;
        var cur = null, startX = 0, startY = 0, lastTouchAt = -1e9;
        function now() { return +new Date(); }
        function match(el) {
            for (; el && el.nodeType === 1; el = el.parentNode)
                if ((el.matches || el.webkitMatchesSelector).call(el, selector))
                    return el;
            return null;
        }
        function off(el) {
            el.classList.remove("pressed");
            el.classList.add("press-out");
            setTimeout(function () { el.classList.remove("press-out"); }, OUT_MS);
        }
        function release() {
            if (cur) {
                off(cur);
                cur = null;
            }
        }
        function press(el) {
            if (el === cur)
                return;
            release();
            if (!el)
                return;
            el.classList.remove("press-out");
            el.classList.add("pressed");
            cur = el;
        }
        function down(target, x, y) {
            if (gate && !gate())
                return;
            startX = x;
            startY = y;
            var el = match(target);
            press(el && host ? host(el) : el);
        }
        function within(el) {
            return !!el && (host ? host(el) : el) === cur;
        }
        function moved(x, y, fallback) {
            if (!cur)
                return;
            var at = doc.elementFromPoint ? doc.elementFromPoint(x, y) : fallback;
            // A drag past the slop is a scroll, not a press.
            if (Math.abs(x - startX) > SLOP || Math.abs(y - startY) > SLOP || !at || !within(match(at)))
                release();
        }
        doc.addEventListener("touchstart", function (e) {
            lastTouchAt = now();
            if (e.touches && e.touches.length > 1)
                release();
            else if (e.touches && e.touches[0])
                down(e.target, e.touches[0].clientX, e.touches[0].clientY);
        }, true);
        doc.addEventListener("touchmove", function (e) {
            var t = e.touches && e.touches[0];
            if (t)
                moved(t.clientX, t.clientY, e.target);
        }, true);
        doc.addEventListener("touchend", release, true);
        doc.addEventListener("touchcancel", release, true);
        doc.addEventListener("mousedown", function (e) {
            if (e.button === 0 && now() - lastTouchAt > 600)
                down(e.target, e.clientX, e.clientY);
        }, true);
        doc.addEventListener("mousemove", function (e) {
            if (!cur)
                return;
            // A move with no button down means the up never came.
            if (e.buttons === 0)
                release();
            else
                moved(e.clientX, e.clientY, e.target);
        }, true);
        doc.addEventListener("mouseup", release, true);
        doc.addEventListener("mouseout", function (e) { if (!e.relatedTarget) release(); }, true);
        doc.addEventListener("wheel", release, true);
        doc.addEventListener("scroll", release, true);
        root.addEventListener("blur", release);
    }
    root.Pressed = { install: install };
})(window);
