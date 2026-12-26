#!/usr/bin/env python3
"""Lightweight PyQt6 tree editor for the XmlCls/libxml2 DOM."""

import sys
import traceback
from ctypes import c_char_p, c_void_p
from pathlib import Path

from PyQt6.QtCore import QByteArray, QEvent, QFileSystemWatcher, QMimeData, QTimer, Qt
from PyQt6.QtGui import QAction, QKeySequence
from PyQt6.QtWidgets import (
    QAbstractItemView, QApplication, QDialog, QDialogButtonBox, QFileDialog, QHBoxLayout,
    QLabel, QLineEdit, QMainWindow, QMessageBox, QInputDialog,
    QPlainTextEdit, QTableWidget, QTableWidgetItem, QToolButton, QTreeWidget, QTreeWidgetItem,
    QVBoxLayout, QWidget,
)
from XmlCls import Error, CError, XmlCls, XmlNode, XmlElement, Position


XML_NODE_ROLE = int(Qt.ItemDataRole.UserRole)
CUT_MIME = "application/x-xmlcls-cut"


class DirectEditor(QDialog):
    """Edit one node as XML and return the replacement text on acceptance."""

    def __init__(self, xml: str, parent=None):
        super().__init__(parent)
        self.setWindowTitle("Direct XML Editor")
        self.resize(800, 600)

        self.editor = QPlainTextEdit(self)
        self.editor.setPlainText(xml)

        save = QAction("Save", self)
        save.setShortcut(QKeySequence.StandardKey.Save)
        save.triggered.connect(self.accept)
        self.addAction(save)

        close = QAction("Close", self)
        close.setShortcut(QKeySequence.StandardKey.Cancel)
        close.triggered.connect(self.reject)
        self.addAction(close)

        layout = QVBoxLayout(self)
        layout.addWidget(self.editor)

        buttons = QDialogButtonBox(
            QDialogButtonBox.StandardButton.Ok |
            QDialogButtonBox.StandardButton.Cancel
        )
        buttons.accepted.connect(self.accept)
        buttons.rejected.connect(self.reject)
        layout.addWidget(buttons)

    def xml(self) -> str:
        return self.editor.toPlainText()


class AddEditor(QDialog):
    """Collect an XmlElement and insert it through the XmlCls interface."""

    def __init__(self, node: XmlNode, pos: Position, parent=None):
        super().__init__(parent)
        self.node = node
        self.pos = pos
        self.result_node = None
        self.setWindowTitle(f"Add {pos.name}")
        self.resize(500, 400)

        layout = QVBoxLayout(self)
        layout.addWidget(QLabel("Name:"))
        self.name = QLineEdit(self)
        layout.addWidget(self.name)
        layout.addWidget(QLabel("Content:"))
        self.content = QPlainTextEdit(self)
        self.content.setMaximumHeight(100)
        layout.addWidget(self.content)
        layout.addWidget(QLabel("Attributes (edit the last row to add another):"))
        self.attributes = QTableWidget(1, 2, self)
        self.attributes.setHorizontalHeaderLabels(["Name", "Value"])
        self.attributes.horizontalHeader().setStretchLastSection(True)
        self.attributes.cellChanged.connect(self._attribute_changed)
        layout.addWidget(self.attributes)

        buttons = QDialogButtonBox(
            QDialogButtonBox.StandardButton.Ok |
            QDialogButtonBox.StandardButton.Cancel
        )
        buttons.accepted.connect(self.add)
        buttons.rejected.connect(self.reject)
        layout.addWidget(buttons)

    def _attribute_changed(self, row, column):
        if row == self.attributes.rowCount() - 1:
            self.attributes.insertRow(self.attributes.rowCount())

    def element(self) -> XmlElement:
        attributes = {}
        for row in range(self.attributes.rowCount()):
            name = self.attributes.item(row, 0)
            value = self.attributes.item(row, 1)
            if name is not None:
                attributes[name.text()] = value.text() if value is not None else ""
        return XmlElement(attributes, self.name.text(), self.content.toPlainText())

    def add(self):
        self.result_node = self.node.Add(self.pos, XmlElement, self.element())
        if self.node.err:
            self.node.err.publish()
            return
        if self.result_node is None:
            return
        self.accept()


class AttributesEditor(QDialog):
    """Edit an element's attributes through XmlNode.Attributes()."""

    def __init__(self, node: XmlNode, attributes: dict[str, str], journaled: bool, parent=None):
        super().__init__(parent)
        self.node = node
        self.original = attributes.copy()
        self.journaled = journaled
        self.changed = False
        self.setWindowTitle("Edit Attributes")
        self.resize(500, 300)

        layout = QVBoxLayout(self)
        layout.addWidget(QLabel("Attributes (clear a name to remove; edit the last row to add):"))
        self.attributes = QTableWidget(len(attributes) + 1, 2, self)
        self.attributes.setHorizontalHeaderLabels(["Name", "Value"])
        self.attributes.horizontalHeader().setStretchLastSection(True)
        for row, (name, value) in enumerate(attributes.items()):
            name_item = QTableWidgetItem(name)
            value_item = QTableWidgetItem(value)
            if journaled and name == "JID":
                name_item.setFlags(name_item.flags() & ~Qt.ItemFlag.ItemIsEditable)
                value_item.setFlags(value_item.flags() & ~Qt.ItemFlag.ItemIsEditable)
                name_item.setToolTip("Journal identity (read-only)")
                value_item.setToolTip("Journal identity (read-only)")
            self.attributes.setItem(row, 0, name_item)
            self.attributes.setItem(row, 1, value_item)
        self.attributes.cellChanged.connect(self._attribute_changed)
        layout.addWidget(self.attributes)

        buttons = QDialogButtonBox(
            QDialogButtonBox.StandardButton.Ok |
            QDialogButtonBox.StandardButton.Cancel
        )
        buttons.accepted.connect(self.apply)
        buttons.rejected.connect(self.reject)
        layout.addWidget(buttons)

    def _attribute_changed(self, row, column):
        if row == self.attributes.rowCount() - 1:
            self.attributes.insertRow(self.attributes.rowCount())

    def apply(self):
        attributes = {}
        for row in range(self.attributes.rowCount()):
            name_item = self.attributes.item(row, 0)
            value_item = self.attributes.item(row, 1)
            name = name_item.text().strip() if name_item else ""
            if not name:
                continue
            if name in attributes:
                QMessageBox.warning(self, "Duplicate Attribute", f"Duplicate attribute: {name}")
                return
            if self.journaled and name == "JID" and name not in self.original:
                QMessageBox.warning(self, "Journal Identity", "JID is managed by the journal")
                return
            attributes[name] = value_item.text() if value_item else ""

        if attributes != self.original:
            self.node.Attributes(attributes)
            if self.node.err:
                self.node.err.publish()
                return
            self.changed = True
        self.accept()


class XmlClsEditor(QMainWindow):
    """Present one XmlCls DOM as one QTreeWidget."""

    def __init__(self, filename: str | None = None):
        super().__init__()
        self.setAcceptDrops(True)
        self.dom: XmlCls | None = None
        self.filename: str | None = None
        self.dirty = False
        self.cut_node: c_void_p | None = None
        self.file_mtime_ns: int | None = None

        self.file_watcher = QFileSystemWatcher(self)
        self.file_watcher.fileChanged.connect(self._file_changed)

        QApplication.clipboard().dataChanged.connect(self.clipboard_changed)

        self.node_items = {}
        self.query_nodes = []
        self.query_index = -1
        self.query_text = ""

        self.path_edit = QLineEdit(self)
        self.path_edit.setPlaceholderText("XPath node query")
        self.path_edit.textEdited.connect(self._query_edited)
        self.path_edit.installEventFilter(self)

        self.query_position = QLabel("", self)
        self.query_position.setMinimumWidth(45)
        self.query_position.setAlignment(Qt.AlignmentFlag.AlignCenter)

        self.query_up = QToolButton(self)
        self.query_up.setArrowType(Qt.ArrowType.UpArrow)
        self.query_up.setToolTip("Previous XPath result")
        self.query_up.clicked.connect(lambda: self._navigate_query(-1))

        self.query_down = QToolButton(self)
        self.query_down.setArrowType(Qt.ArrowType.DownArrow)
        self.query_down.setToolTip("Next XPath result")
        self.query_down.clicked.connect(lambda: self._navigate_query(1))

        query_row = QHBoxLayout()
        query_row.setContentsMargins(0, 0, 0, 0)
        query_row.addWidget(self.path_edit, 1)
        query_row.addWidget(self.query_position)
        query_row.addWidget(self.query_up)
        query_row.addWidget(self.query_down)

        self.tree = QTreeWidget(self)
        self.tree.setSelectionMode(QAbstractItemView.SelectionMode.ExtendedSelection)
        self.tree.setHeaderLabels(["Element", "Content"])
        self.tree.setAlternatingRowColors(True)
        self.tree.currentItemChanged.connect(self._tree_selection_changed)
        self.tree.itemSelectionChanged.connect(self.selection_changed)

        central = QWidget(self)
        layout = QVBoxLayout(central)
        layout.setContentsMargins(0, 0, 0, 0)
        layout.setSpacing(2)
        layout.addLayout(query_row)
        layout.addWidget(self.tree, 1)
        self.setCentralWidget(central)

        self._create_actions()
        self._create_menus()
        self.resize(1000, 700)
        self._update_title()

        if filename:
            self.open_file(filename)

    def _create_actions(self):
        self.open_action = QAction("&Open...", self)
        self.open_action.setShortcut(QKeySequence.StandardKey.Open)
        self.open_action.triggered.connect(self.open)

        self.save_action = QAction("&Save", self)
        self.save_action.setShortcut(QKeySequence.StandardKey.Save)
        self.save_action.triggered.connect(self.save)

        self.quit_action = QAction("&Quit", self)
        self.quit_action.setShortcut(QKeySequence.StandardKey.Quit)
        self.quit_action.triggered.connect(self.close)

        self.copy_action = QAction("&Copy", self)
        self.copy_action.setShortcut(QKeySequence.StandardKey.Copy)
        self.copy_action.triggered.connect(self.copy_xml)

        self.cut_action = QAction("Cu&t", self)
        self.cut_action.setShortcut(QKeySequence.StandardKey.Cut)
        self.cut_action.triggered.connect(self.cut_xml)

        self.paste_action = QAction("&Paste", self)
        self.paste_action.setShortcut(QKeySequence.StandardKey.Paste)
        self.paste_action.triggered.connect(lambda: self.paste_xml(Position.Child))

        self.paste_after_action = QAction("Paste &After", self)
        self.paste_after_action.triggered.connect(lambda: self.paste_xml(Position.After))

        self.paste_before_action = QAction("Paste &Before", self)
        self.paste_before_action.triggered.connect(lambda: self.paste_xml(Position.Before))

        self.add_child_action = QAction("&Child...", self)
        self.add_child_action.triggered.connect(lambda: self.add_element(Position.Child))
        self.add_before_action = QAction("&Before...", self)
        self.add_before_action.triggered.connect(lambda: self.add_element(Position.Before))
        self.add_after_action = QAction("&After...", self)
        self.add_after_action.triggered.connect(lambda: self.add_element(Position.After))

        self.direct_action = QAction("&Direct...", self)
        self.direct_action.setShortcut(QKeySequence(Qt.Key.Key_F2))
        self.direct_action.triggered.connect(self.direct_edit)

        self.attributes_action = QAction("&Attributes...", self)
        self.attributes_action.triggered.connect(self.edit_attributes)
        self.attributes_action.setEnabled(False)

        # The editor's motivating operation; remove if Delete belongs elsewhere.
        self.delete_action = QAction("&Delete", self)
        self.delete_action.setShortcut(QKeySequence.StandardKey.Delete)
        self.delete_action.triggered.connect(self.delete_node)

        self.collapse_all_action = QAction("&Collapse All", self)
        self.collapse_all_action.setShortcut(QKeySequence("Ctrl+Up"))
        self.collapse_all_action.triggered.connect(self.tree.collapseAll)

        self.expand_all_action = QAction("&Expand All", self)
        self.expand_all_action.setShortcut(QKeySequence("Ctrl+Down"))
        self.expand_all_action.triggered.connect(self.tree.expandAll)

        self.create_journal_action = QAction("&Create", self)
        self.create_journal_action.triggered.connect(self.create_journal)

        self.undo_journal_action = QAction("&Undo", self)
        self.undo_journal_action.setShortcut(QKeySequence.StandardKey.Undo)
        self.undo_journal_action.triggered.connect(self.undo_journal)

        self.redo_journal_action = QAction("&Redo", self)
        self.redo_journal_action.setShortcut(QKeySequence.StandardKey.Redo)
        self.redo_journal_action.triggered.connect(self.redo_journal)

        self.mark_release_action = QAction("Mark &Release...", self)
        self.mark_release_action.triggered.connect(self.mark_release)

        self.mark_restore_point_action = QAction("Mark Restore &Point...", self)
        self.mark_restore_point_action.triggered.connect(self.mark_restore_point)

        self.archive_prune_action = QAction("&Archive-Prune", self)
        self.archive_prune_action.triggered.connect(self.archive_prune_journal)

        self.prune_journal_action = QAction("&Prune", self)
        self.prune_journal_action.triggered.connect(self.prune_journal)

    def _create_menus(self):
        file_menu = self.menuBar().addMenu("&File")
        file_menu.addAction(self.open_action)
        file_menu.addAction(self.save_action)
        file_menu.addSeparator()
        file_menu.addAction(self.quit_action)

        edit_menu = self.menuBar().addMenu("&Edit")
        edit_menu.addAction(self.copy_action)
        edit_menu.addAction(self.cut_action)
        edit_menu.addAction(self.paste_action)
        edit_menu.addAction(self.paste_after_action)
        edit_menu.addAction(self.paste_before_action)
        edit_menu.addAction(self.direct_action)
        edit_menu.addAction(self.attributes_action)
        edit_menu.addSeparator()
        edit_menu.addAction(self.delete_action)

        self.add_menu = self.menuBar().addMenu("&Add")
        self.add_menu.addAction(self.add_child_action)
        self.add_menu.addAction(self.add_before_action)
        self.add_menu.addAction(self.add_after_action)
        self.add_menu.setEnabled(False)

        view_menu = self.menuBar().addMenu("&View")
        view_menu.addAction(self.collapse_all_action)
        view_menu.addAction(self.expand_all_action)

        self.journal_menu = self.menuBar().addMenu("&Journal")
        self.journal_menu.addAction(self.create_journal_action)
        self.journal_menu.addAction(self.undo_journal_action)
        self.journal_menu.addAction(self.redo_journal_action)
        self.journal_menu.addSeparator()
        self.journal_menu.addAction(self.mark_release_action)
        self.journal_menu.addAction(self.mark_restore_point_action)
        self.journal_menu.addSeparator()
        self.journal_menu.addAction(self.archive_prune_action)
        self.journal_menu.addAction(self.prune_journal_action)
        self.restore_menu = self.journal_menu.addMenu("&Restore")
        self.restore_menu.setToolTipsVisible(True)
        self.journal_menu.aboutToShow.connect(self.refresh_journal_menu)

    def _update_title(self):
        name = Path(self.filename).name if self.filename else "Untitled"
        mark = "*" if self.dirty else ""
        self.setWindowTitle(f"{name}{mark} - XmlClsEdit")

    def _set_dirty(self, dirty=True):
        self.dirty = dirty
        self._update_title()

    def _confirm_discard(self) -> bool:
        if not self.dirty:
            return True
        answer = QMessageBox.question(
            self, "Unsaved Changes", "Discard the unsaved changes?",
            QMessageBox.StandardButton.Discard | QMessageBox.StandardButton.Cancel,
            QMessageBox.StandardButton.Cancel,
        )
        return answer == QMessageBox.StandardButton.Discard

    def open(self):
        if not self._confirm_discard():
            return
        filename, _ = QFileDialog.getOpenFileName(self, "Open XML", "", "XML files (*.xml);;All files (*)")
        if filename:
            self.open_file(filename)

    @staticmethod
    def _dropped_filename(event) -> str | None:
        urls = event.mimeData().urls()
        if len(urls) != 1 or not urls[0].isLocalFile():
            return None
        if not event.possibleActions() & Qt.DropAction.CopyAction:
            return None
        filename = urls[0].toLocalFile()
        try:
            return filename if Path(filename).is_file() else None
        except OSError:
            return None

    def dragEnterEvent(self, event):
        if self._dropped_filename(event):
            event.setDropAction(Qt.DropAction.CopyAction)
            event.accept()
        else:
            event.ignore()

    def dragMoveEvent(self, event):
        self.dragEnterEvent(event)

    def dropEvent(self, event):
        filename = self._dropped_filename(event)
        if filename and self._confirm_discard():
            event.setDropAction(Qt.DropAction.CopyAction)
            event.accept()
            self.open_file(filename)
        else:
            event.ignore()

    def eventFilter(self, watched, event):
        # Open dropped files over the XPath field, too, without inserting URLs.
        # Leave ordinary text drops to QLineEdit.
        if watched is self.path_edit and event.type() in (
            QEvent.Type.DragEnter, QEvent.Type.DragMove, QEvent.Type.Drop,
        ) and event.mimeData().hasUrls():
            if event.type() == QEvent.Type.Drop:
                self.dropEvent(event)
            else:
                self.dragEnterEvent(event)
            return True
        return super().eventFilter(watched, event)

    def open_file(self, filename: str):
        self.cancel_cut()
        dom = XmlCls(c_char_p(str(filename).encode("utf-8")))
        if dom.err:
            dom.err.publish()
        if not dom.doc:
            self._error("Open failed", getattr(dom.err, "msg", "Unable to parse the XML file"))
            return
        self.dom = dom
        self.filename = str(filename)
        if self.dom.err:
            self._error("Open journal failed", self._dom_error())
        self._set_dirty(False)
        self.populate_tree()
        self.refresh_journal_menu()
        self._watch_file()

    def selection_changed(self):
        current = self.tree.currentItem()
        if not current or not current.isSelected():
            single = len(self.select()) == 1
            self.add_menu.setEnabled(single)
            self.attributes_action.setEnabled(single)
            return

        # Prevent recursive selection notifications.
        self.tree.blockSignals(True)

        try:
            # Deselect selected ancestors.
            parent = current.parent()
            while parent:
                parent.setSelected(False)
                parent = parent.parent()

            # Deselect selected descendants.
            def deselect_children(item):
                for i in range(item.childCount()):
                    child = item.child(i)
                    child.setSelected(False)
                    deselect_children(child)

            deselect_children(current)

        finally:
            self.tree.blockSignals(False)
        single = len(self.select()) == 1
        self.add_menu.setEnabled(single)
        self.attributes_action.setEnabled(single)

    def select(self) -> list[XmlNode]:
        if not self.dom:
            return []

        nodes = []
        for item in self.tree.selectedItems():
            ptr = item.data(0, XML_NODE_ROLE)
            if ptr:
                nodes.append(XmlNode(self.dom, ptr))

        return nodes

    def refresh_journal_menu(self):
        enabled = bool(self.dom and self.dom.HasJournal())
        declared = bool(self.dom and self.dom.XPath("boolean(/*/@JRNL)", bool))
        self.create_journal_action.setEnabled(bool(self.dom) and not enabled and not declared)
        self.undo_journal_action.setEnabled(enabled)
        self.redo_journal_action.setEnabled(enabled)
        self.mark_release_action.setEnabled(enabled)
        self.mark_restore_point_action.setEnabled(enabled)
        self.restore_menu.setEnabled(enabled)
        self.archive_prune_action.setEnabled(enabled)
        self.prune_journal_action.setEnabled(enabled)
        self.restore_menu.clear()

        if not enabled:
            return
        points = self.dom.RestorePoints()
        if not points:
            empty = self.restore_menu.addAction("(No restore points)")
            empty.setEnabled(False)
            return
        for point in reversed(points):
            action = self.restore_menu.addAction(point.jid)
            action.setToolTip(point.note)
            action.setStatusTip(point.note)
            action.triggered.connect(lambda checked=False, jid=point.jid: self.restore(jid))

    def archive_prune_journal(self):
        if not self.dom or not self.dom.HasJournal():
            return
        self.dom.Archive()
        if self.dom.err:
            self.dom.err.publish()
            return
        self.dom.Prune()
        if self.dom.err:
            self.dom.err.publish()
            return
        self.refresh_journal_menu()

    def prune_journal(self):
        if not self.dom or not self.dom.HasJournal():
            return
        self.dom.Prune()
        if self.dom.err:
            self.dom.err.publish()
            return
        self.refresh_journal_menu()

    def create_journal(self):
        if not self.dom or not self.filename:
            return
        filename = f"{Path(self.filename).name}.jrnl"
        self.dom.CreateJournal(filename)
        if self.dom.err:
            self.dom.err.publish()
            return
        self.populate_tree()
        self._set_dirty(True)
        self.refresh_journal_menu()

    def _journal_comment(self, title: str) -> tuple[str, bool]:
        return QInputDialog.getMultiLineText(self, title, "Comment:")

    def mark_release(self):
        note, accepted = self._journal_comment("Mark Release")
        if not accepted:
            return
        jrnl = self.dom.JRNL
        if not jrnl:
            return
        jrnl.MarkRelease(note)
        if jrnl.err:
            jrnl.err.publish()

    def undo_journal(self):
        if not self.dom:
            return
        jrnl = self.dom.JRNL
        if not jrnl:
            return
        jrnl.Undo()
        if jrnl.err:
            jrnl.err.publish()
            return
        self.populate_tree()
        self._set_dirty(True)
        self.refresh_journal_menu()

    def redo_journal(self):
        if not self.dom:
            return
        jrnl = self.dom.JRNL
        if not jrnl:
            return
        jrnl.Redo()
        if jrnl.err:
            jrnl.err.publish()
            return
        self.populate_tree()
        self._set_dirty(True)
        self.refresh_journal_menu()

    def mark_restore_point(self):
        note, accepted = self._journal_comment("Mark Restore Point")
        if not accepted:
            return
        jrnl = self.dom.JRNL
        if not jrnl:
            return
        jrnl.StampState("RestorePoint", note)
        if jrnl.err:
            jrnl.err.publish()
            return
        self._set_dirty(True)
        self.refresh_journal_menu()

    def restore(self, jid: str):
        answer = QMessageBox.question(
            self, "Restore Journal State", f"Restore the document to state {jid}?",
            QMessageBox.StandardButton.Yes | QMessageBox.StandardButton.Cancel,
            QMessageBox.StandardButton.Cancel,
        )
        if answer != QMessageBox.StandardButton.Yes:
            return
        self.dom.Restore(jid)
        if self.dom.err:
            self.dom.err.publish()
            return
        self.populate_tree()
        self._set_dirty(True)
        self.refresh_journal_menu()

    def save(self):
        if not self.dom:
            return
        if not self.filename:
            filename, _ = QFileDialog.getSaveFileName(self, "Save XML", "", "XML files (*.xml);;All files (*)")
            if not filename:
                return
            self.filename = filename

        self.dom.Save(self.filename)
        if self.dom.err:
            self.dom.err.publish()
            return

        self._set_dirty(False)
        self._watch_file()

    def _watch_file(self):
        """Watch the current source file and remember the disk version we loaded/saved."""
        watched = self.file_watcher.files()
        if watched:
            self.file_watcher.removePaths(watched)

        self.file_mtime_ns = None
        if not self.filename:
            return

        path = Path(self.filename)
        try:
            self.file_mtime_ns = path.stat().st_mtime_ns
        except FileNotFoundError:
            return

        self.file_watcher.addPath(str(path))

    def _selected_path(self) -> str:
        node = self.current_node()
        if not node:
            return ""

        path = node.GetPath()
        if node.err:
            return ""
        return path

    def _restore_selection(self, path: str):
        if not path or not self.dom:
            return

        node = self.dom.XPath(path, XmlNode)
        if self.dom.err or not node or not node.node:
            return

        item = self.node_items.get(node.node.value)
        if not item:
            return

        parent = item.parent()
        while parent:
            parent.setExpanded(True)
            parent = parent.parent()

        self.tree.setCurrentItem(item)
        self.tree.scrollToItem(item)

    def _reload_external_change(self):
        """Re-open the source through XmlCls so journal association is revalidated."""
        if not self.filename:
            return

        selection = self._selected_path()
        filename = self.filename
        self.open_file(filename)
        self._restore_selection(selection)

    def _file_changed(self, filename: str):
        path = Path(filename)

        # Editors and generators may replace a file atomically.  QFileSystemWatcher
        # then drops the file watch, so defer briefly until the replacement exists.
        try:
            mtime_ns = path.stat().st_mtime_ns
        except FileNotFoundError:
            QTimer.singleShot(100, lambda: self._file_changed(filename))
            return

        # A queued notification from our own Save() sees the version already
        # recorded by _watch_file() and is ignored.
        if mtime_ns == self.file_mtime_ns:
            if filename not in self.file_watcher.files():
                self.file_watcher.addPath(filename)
            return

        if self.dirty:
            answer = QMessageBox.question(
                self,
                "File Changed",
                f"{path.name} was modified externally.\n\n"
                "Reloading will discard unsaved editor changes. Reload?",
                QMessageBox.StandardButton.Yes | QMessageBox.StandardButton.No,
                QMessageBox.StandardButton.No,
            )
            if answer != QMessageBox.StandardButton.Yes:
                # We have now acknowledged this disk version.  A later external
                # change will produce a different mtime and ask again.
                self.file_mtime_ns = mtime_ns
                if filename not in self.file_watcher.files():
                    self.file_watcher.addPath(filename)
                return

        self._reload_external_change()

    def populate_tree(self):
        self.tree.clear()
        self.add_menu.setEnabled(False)
        self.attributes_action.setEnabled(False)
        self.node_items.clear()
        self.query_nodes = []
        self.query_index = -1
        self.query_text = ""
        self.query_position.clear()
        if not self.dom:
            return
        root = self.dom.XPath("/*", XmlNode)
        if root:
            self._add_node(None, root)
            self.tree.expandToDepth(1)

    def _add_node(self, parent: QTreeWidgetItem | None, node: XmlNode):
        name = node.XPath("name()", str)
        content = self._content_summary(node)
        tooltip = self._attribute_tooltip(node)
        item = QTreeWidgetItem([name, content])
        item.setData(0, XML_NODE_ROLE, c_void_p(node.node.value))
        self.node_items[node.node.value] = item
        item.setToolTip(0, tooltip)
        item.setToolTip(1, tooltip)
        if parent is None:
            self.tree.addTopLevelItem(item)
        else:
            parent.addChild(item)

        for child in node.XPath("./*", list[XmlNode]):
            self._add_node(item, child)

    @staticmethod
    def _content_summary(node: XmlNode) -> str:
        text = node.XPath("normalize-space(text())", str)
        if len(text) > 100:
            text = text[:97] + "..."
        return text

    @staticmethod
    def _attribute_tooltip(node: XmlNode) -> str:
        return "\n".join(
            f'{attribute.XPath("name(.)", str)}    {attribute.XPath("string(.)", str)}'
            for attribute in node.XPath("./@*", list[XmlNode])
        )

    def _tree_selection_changed(self, current, previous):
        if not current or not self.dom:
            return

        ptr = current.data(0, XML_NODE_ROLE)
        if not ptr:
            return

        node = XmlNode(self.dom, ptr if isinstance(ptr, c_void_p) else c_void_p(ptr))
        path = node.GetPath()
        if node.err:
            node.err.publish()
            return

        # A manual query remains visible while its result set is being navigated.
        if self.query_nodes and self.query_text == self.path_edit.text():
            return

        self.path_edit.setText(path)
        self.query_text = ""
        self.query_nodes = []
        self.query_index = -1
        self.query_position.clear()

    def _query_edited(self, text):
        self.query_text = text
        self.query_nodes = []
        self.query_index = -1
        self.query_position.clear()

    def _load_query(self):
        if not self.dom:
            return False

        query = self.path_edit.text().strip()
        if not query:
            return False

        if query != self.query_text or not self.query_nodes:
            self.query_text = query
            self.query_nodes = self.dom.XPath(query, list[XmlNode])
            self.query_index = -1

            if self.dom.err:
                self.dom.err.publish()
                self.query_nodes = []
                self.query_position.clear()
                return False

            if not self.query_nodes:
                self.query_position.setText("0/0")
                return False

        return True

    def _navigate_query(self, step):
        if not self._load_query():
            return

        count = len(self.query_nodes)
        if self.query_index < 0:
            self.query_index = 0 if step > 0 else count - 1
        else:
            self.query_index = (self.query_index + step) % count

        node = self.query_nodes[self.query_index]
        item = self.node_items.get(node.node.value)
        self.query_position.setText(f"{self.query_index + 1}/{count}")

        if not item:
            return

        self.tree.setCurrentItem(item)
        self.tree.scrollToItem(item)
        self.tree.expandItem(item)
        parent = item.parent()
        while parent:
            parent.setExpanded(True)
            parent = parent.parent()

    def current_node(self) -> XmlNode | None:
        if not self.dom:
            return None
        item = self.tree.currentItem()
        ptr = item.data(0, XML_NODE_ROLE) if item else None
        if not ptr:
            return None
        return XmlNode(self.dom, ptr if isinstance(ptr, c_void_p) else c_void_p(ptr))

    def copy_xml(self):
        nodes = self.select()
        if not nodes:
            return

        xml = "\n".join(node.XML() for node in nodes)

        if self.dom.err:
            self.dom.err.publish()
            return

        QApplication.clipboard().setText(xml)

    def cut_xml(self):
        nodes = self.select()
        if not nodes:
            return

        xml = "\n".join(node.XML() for node in nodes)

        if self.dom.err:
            self.dom.err.publish()
            return

        mime = QMimeData()
        mime.setText(xml)
        mime.setData(CUT_MIME, QByteArray(b"cut"))

        self.cut_node = nodes
        QApplication.clipboard().setMimeData(mime)

    def clipboard_changed(self):
        mime = QApplication.clipboard().mimeData()
        if not mime or not mime.hasFormat(CUT_MIME):
            self.cut_node = None

    def cancel_cut(self):
        self.cut_node = None
        clipboard = QApplication.clipboard()
        mime = clipboard.mimeData()
        if mime and mime.hasFormat(CUT_MIME):
            clipboard.setText(mime.text())

    def paste_xml(self, pos: Position):
        if self.cut_node and len(self.cut_node) > 1:
            QMessageBox.warning(
                self, "Multiple Node Move",
                "Moving multiple selected nodes is not supported."
            )
            return

        node = self.current_node()
        clipboard = QApplication.clipboard()
        mime = clipboard.mimeData()
        xml = clipboard.text().strip()
        if not node or not xml:
            return

        if self.cut_node and mime and mime.hasFormat(CUT_MIME):
            self._mutate(self.cut_node[0], "Move", pos, node)
            return
        self._mutate(node, "Add", pos, str, xml)

    def add_element(self, pos: Position):
        nodes = self.select()
        if len(nodes) != 1:
            return
        editor = AddEditor(nodes[0], pos, self)
        if editor.exec() == QDialog.DialogCode.Accepted:
            self.populate_tree()
            self._set_dirty(True)
            self.cancel_cut()

    def edit_attributes(self):
        nodes = self.select()
        if len(nodes) != 1:
            return
        node = nodes[0]
        attributes = node.Attributes()
        if node.err:
            node.err.publish()
            return
        editor = AttributesEditor(node, attributes, self.dom.HasJournal(), self)
        if editor.exec() == QDialog.DialogCode.Accepted and editor.changed:
            self.populate_tree()
            self._set_dirty(True)

    def direct_edit(self):
        node = self.current_node()
        if not node:
            return
        editor = DirectEditor(node.XML(), self)
        if editor.exec() == QDialog.DialogCode.Accepted:
            self._mutate(node, "parse", editor.xml())
    
    def delete_node(self):
        nodes = self.select()
        if not nodes:
            return

        deleted = False

        for node in nodes:
            if not node.Delete():
                if node.err:
                    node.err.publish()
                break
            deleted = True

        if deleted:
            self.populate_tree()
            self._set_dirty(True)
            self.cancel_cut()

    def _mutate(self, node: XmlNode, operation: str, *args):
        result = getattr(node, operation)(*args)

        # Add returns XmlNode; other mutations report errors through the owner.
        target = result if isinstance(result, XmlNode) else node
        if target.err:
            target.err.publish()
            return

        self.populate_tree()
        self._set_dirty(True)
        self.cancel_cut()

    def _dom_error(self) -> str:
        if self.dom and getattr(self.dom, "err", None):
            return self.dom.err.msg or self.dom.err.data or "Unknown XML error"
        return "Unknown XML error"

    def _error(self, title: str, message: str):
        QMessageBox.critical(self, title, message)

    def closeEvent(self, event):
        if self._confirm_discard():
            event.accept()
        else:
            event.ignore()



def ErrorPopup(err: CError | None, parent=None):
    if err is None:
        return

    title = {
        Error.lvl.NOERR: "Information",
        Error.lvl.INFO:  "Information",
        Error.lvl.WARN:  "Warning",
        Error.lvl.ERR:   "Error",
    }.get(err.level, "Error")

    icon = {
        Error.lvl.NOERR: QMessageBox.Icon.Information,
        Error.lvl.INFO:  QMessageBox.Icon.Information,
        Error.lvl.WARN:  QMessageBox.Icon.Warning,
        Error.lvl.ERR:   QMessageBox.Icon.Critical,
    }.get(err.level, QMessageBox.Icon.Critical)

    box = QMessageBox(parent)
    box.setIcon(icon)
    box.setWindowTitle(title)
    box.setText(err.msg or title)
    if err.data:
        box.setDetailedText(err.data)
    box.exec()


def main() -> int:
    app = QApplication(sys.argv)

    console_publish = Error.publisher

    def QWin_raise_on_error(error):
        console_publish(error)
        if error.level == Error.lvl.ERR:
            dialog = QMessageBox()
            dialog.setIcon(QMessageBox.Icon.Critical)
            dialog.setWindowTitle(error.level.name)
            dialog.setText(error.msg)
            dialog.setInformativeText(error.data)
            dialog.setDetailedText("".join(traceback.format_stack()))
            dialog.exec()

    Error.publisher = QWin_raise_on_error

    filename = sys.argv[1] if len(sys.argv) > 1 else None
    window = XmlClsEditor(filename)
    window.show()
    return app.exec()


if __name__ == "__main__":
    raise SystemExit(main())