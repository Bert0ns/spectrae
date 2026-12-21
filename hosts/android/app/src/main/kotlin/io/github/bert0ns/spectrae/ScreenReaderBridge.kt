package io.github.bert0ns.spectrae

import android.graphics.Rect
import android.os.Bundle
import android.view.MotionEvent
import android.view.View
import android.view.accessibility.AccessibilityEvent
import android.view.accessibility.AccessibilityManager
import android.view.accessibility.AccessibilityNodeInfo
import android.view.accessibility.AccessibilityNodeInfo.AccessibilityAction
import android.view.accessibility.AccessibilityNodeProvider

/**
 * Exposes the overlay that the native host draws on the SDL surface to TalkBack, as virtual views.
 * The nodes, their labels, and what their actions do all come from C++ (hosts/android/accessibility);
 * this class only translates them to and from Android's accessibility framework.
 *
 * Nothing runs while no screen reader is on: the view reports no provider, hover events go to SDL,
 * and the native side neither lays out nor reports anything.
 */
internal class ScreenReaderBridge(private val view: View) : AccessibilityNodeProvider() {

    private class Node(
        val id: Int,
        val role: Int,
        val selected: Boolean,
        val focused: Boolean,
        val actions: Int,
        val bounds: Rect,
        val label: String,
    )

    private val manager = view.context.getSystemService(AccessibilityManager::class.java)
    private var active = false
    private var nodes: List<Node> = emptyList()
    private var accessibilityFocus = View.NO_ID
    private var hovered = View.NO_ID

    private val stateListener = AccessibilityManager.TouchExplorationStateChangeListener { refreshActive() }
    private val enabledListener = AccessibilityManager.AccessibilityStateChangeListener { refreshActive() }

    fun install() {
        view.accessibilityDelegate = object : View.AccessibilityDelegate() {
            override fun getAccessibilityNodeProvider(host: View): AccessibilityNodeProvider? =
                if (active) this@ScreenReaderBridge else null
        }
        view.setOnHoverListener { _, event -> active && onHover(event) }
        manager.addTouchExplorationStateChangeListener(stateListener)
        manager.addAccessibilityStateChangeListener(enabledListener)
        refreshActive()
    }

    fun uninstall() {
        manager.removeTouchExplorationStateChangeListener(stateListener)
        manager.removeAccessibilityStateChangeListener(enabledListener)
        view.setOnHoverListener(null)
        view.accessibilityDelegate = null
        if (active) {
            active = false
            nodes = emptyList()
            // Without this, the native side stays on after TalkBack goes off while no Activity exists.
            nativeSetScreenReader(false)
        }
    }

    /** Called on the UI thread after the native side reported new nodes or a message. */
    fun onNativeUpdate(announcement: String?) {
        if (!active) {
            return
        }
        nodes = readNodes()
        if (nodes.none { it.id == accessibilityFocus }) {
            accessibilityFocus = View.NO_ID
        }
        if (nodes.none { it.id == hovered }) {
            hovered = View.NO_ID
        }
        val changed = event(AccessibilityEvent.TYPE_WINDOW_CONTENT_CHANGED)
        changed.contentChangeTypes = AccessibilityEvent.CONTENT_CHANGE_TYPE_SUBTREE
        view.onInitializeAccessibilityEvent(changed)
        view.parent?.requestSendAccessibilityEvent(view, changed)
        if (!announcement.isNullOrEmpty()) {
            @Suppress("DEPRECATION")
            view.announceForAccessibility(announcement)
        }
    }

    private fun refreshActive() {
        val now = manager.isEnabled && manager.isTouchExplorationEnabled
        if (now == active) {
            return
        }
        active = now
        if (!now) {
            nodes = emptyList()
            accessibilityFocus = View.NO_ID
            hovered = View.NO_ID
        }
        nativeSetScreenReader(now)
    }

    private fun readNodes(): List<Node> {
        val packed = nativeAccessibilityNodes() ?: return emptyList()
        val ints = packed[0] as IntArray
        @Suppress("UNCHECKED_CAST")
        val labels = packed[1] as Array<String>
        return labels.indices.map { i ->
            val at = i * INTS_PER_NODE
            Node(
                id = ints[at],
                role = ints[at + 1],
                selected = ints[at + 2] != 0,
                focused = ints[at + 3] != 0,
                actions = ints[at + 4],
                bounds = Rect(ints[at + 5], ints[at + 6], ints[at + 7], ints[at + 8]),
                label = labels[i],
            )
        }
    }

    private fun node(id: Int): Node? = nodes.firstOrNull { it.id == id }

    override fun createAccessibilityNodeInfo(virtualViewId: Int): AccessibilityNodeInfo? {
        if (virtualViewId == HOST_VIEW_ID) {
            @Suppress("DEPRECATION") // The constructors need API 30; minSdk is 28.
            val info = AccessibilityNodeInfo.obtain(view)
            view.onInitializeAccessibilityNodeInfo(info)
            nodes.forEach { info.addChild(view, it.id) }
            return info
        }
        val node = node(virtualViewId) ?: return null
        @Suppress("DEPRECATION")
        val info = AccessibilityNodeInfo.obtain(view, virtualViewId)
        info.setParent(view)
        info.packageName = view.context.packageName
        info.className = when (node.role) {
            ROLE_BUTTON -> "android.widget.Button"
            ROLE_SLIDER -> "android.widget.SeekBar"
            ROLE_LIST -> "android.widget.ScrollView"
            else -> "android.widget.TextView"
        }
        if (node.role == ROLE_TEXT) {
            info.text = node.label
        } else {
            info.contentDescription = node.label
        }
        @Suppress("DEPRECATION")
        info.setBoundsInParent(node.bounds)
        val origin = IntArray(2)
        view.getLocationOnScreen(origin)
        val screen = Rect(node.bounds)
        screen.offset(origin[0], origin[1])
        info.setBoundsInScreen(screen)
        info.isVisibleToUser = true
        info.isEnabled = true
        info.isSelected = node.selected
        info.isFocusable = node.actions and ACTION_FOCUS != 0
        info.isFocused = node.focused
        info.isClickable = node.actions and ACTION_CLICK != 0
        info.isScrollable = node.actions and (ACTION_SCROLL_FORWARD or ACTION_SCROLL_BACKWARD) != 0
        if (info.isClickable) {
            info.addAction(AccessibilityAction.ACTION_CLICK)
        }
        if (node.actions and ACTION_SCROLL_FORWARD != 0) {
            info.addAction(AccessibilityAction.ACTION_SCROLL_FORWARD)
        }
        if (node.actions and ACTION_SCROLL_BACKWARD != 0) {
            info.addAction(AccessibilityAction.ACTION_SCROLL_BACKWARD)
        }
        info.isAccessibilityFocused = accessibilityFocus == virtualViewId
        info.addAction(
            if (accessibilityFocus == virtualViewId) {
                AccessibilityAction.ACTION_CLEAR_ACCESSIBILITY_FOCUS
            } else {
                AccessibilityAction.ACTION_ACCESSIBILITY_FOCUS
            },
        )
        return info
    }

    override fun findFocus(focus: Int): AccessibilityNodeInfo? =
        if (focus == AccessibilityNodeInfo.FOCUS_ACCESSIBILITY && accessibilityFocus != View.NO_ID) {
            createAccessibilityNodeInfo(accessibilityFocus)
        } else {
            null
        }

    override fun performAction(virtualViewId: Int, action: Int, arguments: Bundle?): Boolean {
        if (virtualViewId == HOST_VIEW_ID) {
            return view.performAccessibilityAction(action, arguments)
        }
        val node = node(virtualViewId) ?: return false
        return when (action) {
            AccessibilityNodeInfo.ACTION_ACCESSIBILITY_FOCUS -> {
                if (accessibilityFocus == virtualViewId) {
                    return false
                }
                val old = accessibilityFocus
                accessibilityFocus = virtualViewId
                if (old != View.NO_ID) {
                    send(old, AccessibilityEvent.TYPE_VIEW_ACCESSIBILITY_FOCUS_CLEARED)
                }
                send(virtualViewId, AccessibilityEvent.TYPE_VIEW_ACCESSIBILITY_FOCUSED)
                if (node.actions and ACTION_FOCUS != 0) {
                    nativeAccessibilityAction(virtualViewId, NATIVE_FOCUS)
                }
                true
            }
            AccessibilityNodeInfo.ACTION_CLEAR_ACCESSIBILITY_FOCUS -> {
                if (accessibilityFocus != virtualViewId) {
                    return false
                }
                accessibilityFocus = View.NO_ID
                send(virtualViewId, AccessibilityEvent.TYPE_VIEW_ACCESSIBILITY_FOCUS_CLEARED)
                true
            }
            AccessibilityNodeInfo.ACTION_CLICK -> nativeAction(node, ACTION_CLICK, NATIVE_CLICK) {
                send(virtualViewId, AccessibilityEvent.TYPE_VIEW_CLICKED)
            }
            AccessibilityNodeInfo.ACTION_SCROLL_FORWARD ->
                nativeAction(node, ACTION_SCROLL_FORWARD, NATIVE_SCROLL_FORWARD) {}
            AccessibilityNodeInfo.ACTION_SCROLL_BACKWARD ->
                nativeAction(node, ACTION_SCROLL_BACKWARD, NATIVE_SCROLL_BACKWARD) {}
            else -> false
        }
    }

    private inline fun nativeAction(node: Node, bit: Int, native: Int, after: () -> Unit): Boolean {
        if (node.actions and bit == 0) {
            return false
        }
        nativeAccessibilityAction(node.id, native)
        after()
        return true
    }

    // Touch exploration: the finger hovers over the nodes, and TalkBack focuses the one under it.
    private fun onHover(event: MotionEvent): Boolean {
        val target = when (event.actionMasked) {
            MotionEvent.ACTION_HOVER_ENTER, MotionEvent.ACTION_HOVER_MOVE -> {
                val x = event.x.toInt()
                val y = event.y.toInt()
                nodes.lastOrNull { it.bounds.contains(x, y) }?.id ?: View.NO_ID
            }
            MotionEvent.ACTION_HOVER_EXIT -> View.NO_ID
            else -> return false
        }
        if (target != hovered) {
            val old = hovered
            hovered = target
            if (target != View.NO_ID) {
                send(target, AccessibilityEvent.TYPE_VIEW_HOVER_ENTER)
            }
            if (old != View.NO_ID) {
                send(old, AccessibilityEvent.TYPE_VIEW_HOVER_EXIT)
            }
        }
        return true
    }

    private fun send(virtualViewId: Int, type: Int) {
        val parent = view.parent ?: return
        val node = node(virtualViewId)
        val event = event(type)
        event.packageName = view.context.packageName
        event.setSource(view, virtualViewId)
        if (node != null) {
            event.text.add(node.label)
            event.isEnabled = true
        }
        parent.requestSendAccessibilityEvent(view, event)
    }

    @Suppress("DEPRECATION") // The constructor needs API 30; minSdk is 28.
    private fun event(type: Int): AccessibilityEvent = AccessibilityEvent.obtain(type)

    companion object {
        // Must match hosts/android/accessibility.hpp (the static_asserts in main.cpp pin them).
        private const val INTS_PER_NODE = 9
        private const val ROLE_BUTTON = 0
        private const val ROLE_TEXT = 1
        private const val ROLE_SLIDER = 2
        private const val ROLE_LIST = 3
        private const val ACTION_CLICK = 1
        private const val ACTION_FOCUS = 2
        private const val ACTION_SCROLL_FORWARD = 4
        private const val ACTION_SCROLL_BACKWARD = 8
        private const val NATIVE_CLICK = 0
        private const val NATIVE_FOCUS = 1
        private const val NATIVE_SCROLL_FORWARD = 2
        private const val NATIVE_SCROLL_BACKWARD = 3

        @JvmStatic private external fun nativeSetScreenReader(active: Boolean)
        @JvmStatic private external fun nativeAccessibilityAction(virtualViewId: Int, action: Int)
        @JvmStatic private external fun nativeAccessibilityNodes(): Array<Any>?
    }
}
