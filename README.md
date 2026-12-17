# XmlCls

## Overview
`XmlCls` is a lightweight C++ wrapper around **libxml2** that provides safer, more expressive access to XML documents, nodes, and XPath queries. It is designed for configuration-driven systems where XML is the primary interchange format and where explicit error propagation is preferred over exceptions.

Key characteristics:
- No exception throwing; all failures are reported through an explicit `Error` structure.
- Lightweight C++ wrappers around `libxml2` document, node, and XPath objects.
- Strongly-typed XPath accessors using templates.
- Optional XML mutation journaling through `XmlJrnl`.
- Minimal policy assumptions, making it suitable for console, GUI, embedded-host, or service environments.

The design aligns well with systems that require deterministic behavior, auditability, and predictable error handling.

## Release identity

The first annotated release tag is `1.0.0`. Earlier development revisions have no release tags.
Use `git rev-parse '1.0.0^{commit}'` to resolve the tag to a commit.

`XmlClsVersion.h` defines `XMLCLS_VERSION` for Make and CMake builds, including
source archives without Git metadata. The installed headers report the build-time
version. Query the linked implementation without opening an XML document.

| Caller | Include or import | Version query |
|---|---|---|
| C++ | `#include "XmlCls.h"` | `XmlDoc::Version()` |
| C | `#include "XmlClsVersion.h"` | `XmlCls_Version()` |
| Python | `from XmlCls import XmlCls` | `XmlCls.Version()` |

C and C++ return a borrowed string valid while the library remains loaded.
Python decodes that result. Keep the Python adapter and shared library together.

On Linux, `make version` compares the header with the shared library and reports
the current checkout commit when available. The checkout commit describes the
source directory. The version string itself contains no Git metadata.
Use `make -B -j2 check` before tagging a release. The tests require an exact
header and library match for this build. Downstream projects choose their own
supported version ranges.

## Files
- **XmlCls.h** – Public C++ API declarations: classes, methods, and inline helpers.
- **XmlCls.cpp** – Parsing, XPath evaluation, mutation, journaling, and undo implementations.
- **XmlClsLib.cpp** – Language-neutral `extern "C"` facade over the C++ `XmlDoc`, `XmlNode`, and `XmlJrnl` APIs.
- **XmlCls.py** – Lightweight Python/`ctypes` interface over `libXmlCls.so`, preserving the C++ document, node, XPath, mutation, journal, and error semantics.
- **XmlClsEdit.py** – Lightweight PyQt6 tree editor built on the Python interface, including XPath result navigation.

## Dependencies
- **libxml2** (headers and library)
- **Python 3.10 or later** (optional Python interface and editor)
- **PyQt6** (optional editor)

Typical Linux packages:
```bash
libxml2-dev    (Debian/Ubuntu)
libxml2-devel  (RHEL/CentOS/Fedora)
```

On Windows, libxml2 must be provided explicitly (vcpkg, Conan, or a locally built distribution).

PyQt6 may be installed into the active Python environment with:

```bash
python3 -m pip install PyQt6
```

## Building and Installing

The build produces two libraries:

| File | Contents | Used by |
|---|---|---|
| `XmlCls.a` | Static C++ library (`XmlCls`, `Error`, base64) | C++ programs that link statically: pass the path, or `-l:XmlCls.a` |
| `libXmlCls.so` | `extern "C"` facade plus all of `XmlCls.a` (C ABI and C++ API) | `XmlCls.py` via `CDLL()`; C and C++ programs via `-lXmlCls` |

`XmlCls.a` has no `lib` prefix, so `-lXmlCls` always selects `libXmlCls.so`.
Install `XmlCls.h`, `Error.h` and `XmlClsVersion.h` together. The library keeps base64 private.

### Make (Linux)

The Makefile expects the cpp-base64 sources (`base64.cpp`, `base64.h`) in
`../cpp-base64`; override with `BASE64_DIR=...`.

```bash
make                    # XmlCls.a, libXmlCls.so, and ./test (linked with -lXmlCls)
./test
sudo make install       # /usr/local/lib and /usr/local/include, then ldconfig
sudo make uninstall
```

`install` and `uninstall` follow the GNU conventions: `PREFIX` (default
`/usr/local`), `LIBDIR` (default `$(PREFIX)/lib`), `INCLUDEDIR` (default
`$(PREFIX)/include`), and `DESTDIR` for staged or package installs. `ldconfig` is
run only for a live install as root; it is skipped when `DESTDIR` is set or when
installing as an ordinary user (for example `make install PREFIX=$HOME/.local`).

After installation:

```bash
g++ -std=c++17 $(pkg-config --cflags libxml-2.0) app.cpp -lXmlCls -lxml2          # shared
g++ -std=c++17 $(pkg-config --cflags libxml-2.0) app.cpp -l:XmlCls.a -lxml2       # static
```

A program linked against a `libXmlCls.so` outside the loader's search path needs
an rpath (`-Wl,-rpath,<dir>`) or `LD_LIBRARY_PATH` at run time.

### CMake

CMake builds the same names on Linux and macOS (`libXmlCls.dylib` on macOS), plus
`libXmlCls.a`, a static form of the C-ABI library used for iOS/iPadOS where
shared libraries are not available. On Windows the names are `XmlCls.lib`,
`XmlClsLib.dll`, and `XmlClsLib_static.lib`, since a `XmlCls.dll` import library
would collide with the static `XmlCls.lib`.

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
cmake --install build            # default prefix /usr/local; override with --prefix
```

## Core Concepts

### Explicit Error Handling

`XmlCls` does not use exceptions for normal library failures. Operations report
status through an `Error` value containing a severity level, message, and
optional diagnostic data. C++ objects expose this value as `err`; no heap-owned
`Error*` is required for ordinary error propagation.

Journal conflicts are deliberately distinguished from implementation failures.
An undo that cannot be applied because of a later, incompatible journal
transaction reports `lvl::INFO` with a `"Conflict"` message. Conflict resolution
is policy and is therefore left to the consuming editor, GUI, or application.

### XPath as the Primary Navigation Mechanism

XPath is the primary mechanism for both document queries and structural
navigation. This avoids manual libxml2 sibling/child traversal where text,
CDATA, comments, and other non-element nodes can obscure the XML structure of
interest.

`XmlDoc::XPath<T>()` and `XmlNode::XPath<T>()` provide typed results for:

- `std::string`
- `double`
- `int`
- `bool`
- `std::vector<XmlNode>`

For scalar requests, a node-set resolving to one node is implicitly converted
using the corresponding XPath value of that node. For example:

```cpp
std::string name = doc.XPath<std::string>("/Config/@Name");
double voltage   = doc.XPath<double>("/Config/@Voltage");
bool enabled     = doc.XPath<bool>("/Config/@Enabled");
```

The caller therefore specifies the desired C++ type rather than repeatedly
embedding `string(.)`, `number(.)`, or `boolean(.)` conversion logic.

### Canonical `XmlDoc` and Transient `XmlNode`

An `XmlDoc` is the canonical C++ wrapper for one libxml2 DOM. The association is
stored in `xmlDoc::_private`, allowing an `XmlNode` constructed from an
`xmlNodePtr` to recover its owning `XmlDoc` without a global document map.

`XmlNode` is intentionally lightweight and transient. It does not own the
underlying node and can be constructed temporarily for XPath evaluation,
serialization, or mutation.

`XmlNode::GetPath()` remains available for diagnostics, but structural XPath is
not used as persistent journal identity because a path can change as the DOM is
modified.

## Python Interface

A lightweight Python interface is provided for applications and scripting environments that need the core `XmlCls` navigation model without duplicating the C++ implementation.

The Python layer uses `ctypes` only as the ABI bridge into `libXmlCls.so`; it does not independently implement parsing, XPath, mutation, or journaling with libxml2. `XmlCls` represents the C++ `XmlDoc` and `XmlNode` remains a lightweight wrapper around an `xmlNodePtr`. Document and node-relative XPath therefore use the same canonical C++ implementation and error semantics as native callers.

Supported typed XPath results currently include:

- `str`
- `float`
- `int`
- `bool`
- `XmlNode`
- `list[XmlNode]`

For example:

```python
from XmlCls import XmlCls

if __name__ == "__main__":
    dom = XmlCls("<root><child value='3.14'>text</child></root>")

    pi = dom.XPath("//child/@value", float)
    print(pi)

    txt = dom.XPath("//child", str)
    print(txt)

    child = dom.XPath("//child")
    val_str = child.XPath("@value", str)
    print(val_str)

    print(child.XML())
```

Output:

```text
3.14
text
3.14
<child value="3.14">text</child>
```

The serialized XML uses libxml2's serialization conventions. In the example above, the input attribute uses single quotes (`value='3.14'`), while serialization produces the equivalent double-quoted form (`value="3.14"`). Applications should therefore treat serialized XML as XML rather than expect byte-for-byte preservation of the original source formatting.

As in the C++ interface, routine XML and XPath errors are reported through an `Error` object rather than exceptions. Exceptions are reserved for programming/API-contract errors that require programmer intervention.

### `libXmlCls.so`

The C++ API is exposed through a language-neutral `extern "C"` facade in
`libXmlCls.so`. The facade is intentionally an ABI adapter rather than a second
XML implementation: parsing, XPath evaluation, node mutation, journaling, and
path generation delegate to the corresponding `XmlDoc`, `XmlNode`, or
`XmlJrnl` methods.

The interface now covers document construction and lifetime, typed XPath,
journal access and state operations, node serialization and structural paths,
and all editor mutation operations. Representative entry points include:

```c
void* XmlDoc_FromFile(const char* filename);
void* XmlDoc_FromXML(const char* XML);
void* XmlDoc_Attach(xmlDocPtr raw);
void XmlDoc_Free(void* owner);

void XmlDoc_Save(void* owner, const char* filename);
void XmlDoc_OpenJournal(void* owner, const char* filename);
void XmlDoc_CreateJournal(void* owner, const char* filename, const char* XML);
int XmlDoc_HasJournal(void* owner);
void* XmlDoc_Journal(void* owner);

const char* XmlDoc_XPathString(void* owner, xmlNodePtr node, const char* query);
double XmlDoc_XPathDouble(void* owner, xmlNodePtr node, const char* query);
int XmlDoc_XPathInt(void* owner, xmlNodePtr node, const char* query);
int XmlDoc_XPathBool(void* owner, xmlNodePtr node, const char* query);
xmlNodePtr XmlDoc_XPathNode(void* owner, xmlNodePtr node, const char* query);
size_t XmlDoc_XPathNodes(void* owner, xmlNodePtr node, const char* query,
                         xmlNodePtr* nodes, size_t capacity);

const char* XmlNode_XML(xmlNodePtr node);
const char* XmlNode_GetPath(xmlNodePtr node);
xmlNodePtr XmlNode_Parse(xmlNodePtr node, const char* XML);
xmlNodePtr XmlNode_AddChild(xmlNodePtr node, const char* XML);
xmlNodePtr XmlNode_AddBefore(xmlNodePtr node, const char* XML);
xmlNodePtr XmlNode_AddAfter(xmlNodePtr node, const char* XML);
void XmlNode_MoveChild(xmlNodePtr node, xmlNodePtr parent);
void XmlNode_MoveBefore(xmlNodePtr node, xmlNodePtr sibling);
void XmlNode_MoveAfter(xmlNodePtr node, xmlNodePtr sibling);
void XmlNode_Delete(xmlNodePtr node);

void XmlJrnl_Undo(void* journal);
void XmlJrnl_Redo(void* journal);
void XmlJrnl_MarkRelease(void* journal, const char* note);
const char* XmlJrnl_StampState(void* journal, const char* type, const char* note);
void XmlJrnl_Restore(void* journal, const char* jid);
void XmlJrnl_Archive(void* journal);
void XmlJrnl_Prune(void* journal);
```

`XmlNode_GetPath()` is a thin wrapper around `XmlNode::GetPath()`. The editor
uses it to display the structural XPath of the selected node without duplicating
libxml2 traversal in either the C or Python layer.

#### Error propagation across the C ABI

The C++ library reports operational failures through `struct Error` rather than
exceptions:

```cpp
struct Error {
    lvl level;
    std::string msg;
    std::string data;
};
```

The C facade preserves the same information in its C-compatible `CError`
representation. Errors produced by a C++ `XmlDoc` or `XmlNode` operation are
moved by value into the corresponding thread-local C error channel and retrieved
with `XmlDoc_Error()` or `XmlNode_Error()`. These channels own their `Error`
values, not pointers to temporary or embedded objects. Each retrieval converts
the stored value to an independently allocated `CError` and clears the channel.
Python copies its severity, message, and diagnostic data into a Python-owned
`Error` object, then calls `FreeCError()` to release the C allocation.

Consequently, the same diagnostic information follows an operation through the
entire stack:

```text
XmlDoc / XmlNode / XmlJrnl
        ↓
      Error
        ↓
 libXmlCls.so thread-local Error
        ↓
   allocated CError
        ↓
   Python Error
        ↓
 XmlClsEdit ErrorPopup
```

The adapters do not invent a second success/failure convention. C++ `void`
operations such as `XmlNode::Delete()`, `parse()`, and the Move methods remain
void-style operations in Python; the caller invokes the method and then
inspects the object's `err`. Methods such as `AddChild()` that return an
`XmlNode` report failures through the corresponding `err` channel; the Python
adapter propagates the retrieved error to its owning document.

Strings returned by the C facade are borrowed thread-local strings and must be
copied by callers that need to retain them across subsequent interface calls.
All object code linked into `libXmlCls.so`, including objects extracted from
static libraries, must be compiled as position-independent code (`-fPIC`).

### `XmlClsEdit.py`

`XmlClsEdit.py` presents the source DOM as a `QTreeWidget`. Each tree item stores
the corresponding `xmlNodePtr`; a lightweight Python `XmlNode` is created only
when an operation needs it. The canonical `XmlCls` document remains alive for
the lifetime of the editor window.

Run the editor with an optional XML filename:

```bash
python3 XmlClsEdit.py
python3 XmlClsEdit.py PonziCoin.xml
```

Between the menu bar and XML tree, the editor provides an XPath navigation
field with a result-position indicator and Up/Down navigation buttons. Selecting
a tree item displays that node's `XmlNode::GetPath()` value in the field.

The field can also be edited as an XPath node-list query. The Up/Down buttons
evaluate the query as `list[XmlNode]`, move the tree cursor among the matching
nodes, expand and scroll the tree as required, and display the current position
as `N/M` (for example, `3/7`). Navigation wraps at either end of the result set.
A query with no matching nodes displays `0/0`. While navigating a result set,
the manually entered XPath remains in the field rather than being replaced by
the structural path of each selected result.

The menus provide:

- **File**: Open, Save, and Quit.
- **Edit**: Copy or Cut XML, paste as a child, paste before or after the selected
  node, delete the selected node, and directly edit the selected XML fragment.
- **View**: Collapse All and Expand All.
- **Journal**: Create, Undo, Redo, Mark Release, Mark Restore Point, and a
  Restore submenu populated from the attached journal.

The window title marks unsaved source-DOM changes with `*`. Structural drag and
drop is intentionally deferred. Attribute editing is available through the
Direct XML editor.

The editor and native C++ API use the same mutation implementation. Python does
not independently reproduce Add, Modify, Deletion, Undo, or Restore semantics;
those operations cross the C ABI into `XmlCls`.

Cut places the selected node's serialized XML on the system clipboard, so it
can still be pasted into another application. The editor also retains the
source `xmlNodePtr` and adds a private clipboard MIME marker. While that marker
remains present, the first Paste, Paste Before, or Paste After moves the live
node through `MoveChild()`, `MoveBefore()`, or `MoveAfter()` instead of parsing
a copy. Replacing the clipboard from any application removes the marker and
cancels the pending move. After a successful move, the XML remains ordinary
clipboard text and subsequent pastes create copies.

## Creating, Saving and Editing

### Creating a new document

The `XmlDoc(const std::string)` constructor parses a complete XML document held in memory, so a new file
starts from a minimal string. It has no file yet; `Save(filename)` supplies one:

```cpp
XmlDoc doc("<SYW><git_server/><git_user/></SYW>");
HANDLE_ERR(doc.err);

doc.Save("/home/danny/.syw.xml");    // writes the file, sets the document URL
HANDLE_ERR(doc.err);
```

Until a name is given, the document's URL is the placeholder `noname.xml`. Calling `Save()` with no
argument at that point would write `noname.xml` in the current directory, so always call
`Save(filename)` first.

### Saving: `Save()` and `Save(filename)`

| Call | Writes to | Notes |
|------|-----------|-------|
| `Save(const char* filename)` | `filename` | "Save As". On success the document URL becomes `filename`. |
| `Save()` | the document URL | The file the document was read from, or the last `Save(filename)`. Returns silently (no write, no error) if there is no URL. |

Output is UTF-8, pretty-printed, with an XML declaration. Write failures are reported through `doc.err`
(libxml2's message, `data` = filename). A `NULL` filename or a null document returns without doing anything;
an immutable document (invalid journal) is not written and `err` is a `lvl::WARN` "Source DOM is immutable".

With a journal attached, saving is transactional: the file is locked; the on-disk `STATE_JID` must still
equal the one this DOM was loaded with (otherwise nothing is written and `err` is a `lvl::WARN` "DOM has
changed since it was opened", meaning another writer saved first); a `Save` state is stamped; the journal is
written and flushed first, then the source file. See *Persistent Journal Association*.

### Changing values: `parse()` and `Attributes()`

There is no separate "set text" call. An element, text included, is replaced as a whole with
`XmlNode::parse(xml)`:

```cpp
XmlNode user = doc.XPath<XmlNode>("/SYW/git_user");
user.parse("<git_user>dholstei</git_user>");
HANDLE_ERR(user.err);
doc.Save();
```

`parse()` details:

- `xml` must be one well-formed element; its root element replaces the node (attributes and children
  included). The new root may have a different name. Text in `xml` must already be XML-escaped
  (`&amp;`, `&lt;`).
- The old node is freed and the wrapper is updated to point at the new one. **Any other `XmlNode` or
  `xmlNodePtr` to the old node or its descendants is dangling afterwards.** Re-select with XPath.
- Whitespace-only text nodes in `xml` are kept (reading a file or string with the `XmlDoc` constructors drops
  them).
- Failures set `node.err`: immutable document (`lvl::WARN`), `xml` not parseable, or no root element (`data` = the first 200
  characters of `xml`). A wrapper with no node does nothing.
- With journaling on, the node is given a JID, the previous XML is logged as a *Modify* action and the JID
  moves to the new node, so `Undo()` restores the old element.

To change only attributes use `node.Attributes(std::map<std::string, std::string>)`; `node.Attributes()`
returns the current ones.

## Mutation Journaling

### `XmlJrnl`

`XmlJrnl` extends `XmlDoc` with a journal DOM permanently associated with one
canonical source `XmlDoc`:

```cpp
XmlDoc& source_doc;
```

The reference cannot be rebound after construction. This prevents journal
operations from accidentally being applied to a different open DOM.

A journal is organized as nested `<Release>` nodes. `active_release` identifies
the deepest currently open release and `rel_no` contains its numeric path; for
example `{0, 2, 1}` represents Release `0.2.1`.

`OpenJournal()` and `CreateJournal()` are deleted on `XmlJrnl` itself so that a
journal cannot recursively journal another journal.

`Undo()` reverses the most recent live Change and `Redo()` reapplies reversed
Changes in their original order. Modify and Add capture the additional forward
XML needed for Redo when first undone; Delete and Move reuse their recorded
identity and structural anchors. Recording a new mutation after Undo preserves
the abandoned history but marks that branch non-redoable.

### Journal Archiving and Pruning

`XmlJrnl::Archive()` and `XmlJrnl::Prune()` are separate operations: archiving
preserves the complete journal history in an external file; pruning replaces
the active journal with a compact checkpoint. **Archive does not prune.**

`Archive()` requires a valid, mutable source document and a named journal file.
It serializes the complete journal *before* adding an Archive state and writes
that snapshot to `<journal filename>.archive.<UTC timestamp>` (colons in the
timestamp are replaced with hyphens). The default `archiver` callback writes a
`.tmp` file, flushes and syncs it, then renames it to the archive filename.
Applications may supply an alternative `archiver` callback. After a successful
archive, `Archive()` stamps an `Archive` state containing the archive filename
and calls `source_doc.Save()` to commit the updated state and journal. Failures
are reported through `err`.

`Prune()` requires a valid, mutable source document and a named journal file.
It retains the source document's committed `STATE_JID` checkpoint, the latest
`Archive` state (if distinct), and a newly stamped `Prune` state. It constructs
a replacement journal with a fresh `JRNL/Release[@Number='0']/Release[@Number='1']`
structure, saves it, rebuilds the active release and JID map, and saves the
source document. Earlier journal changes and release history are discarded from
the active journal; therefore **archive before pruning** when historical
recovery is required. A failure to save the replacement journal restores the
prior in-memory journal root, and errors are reported through `err`.

Neither method automatically invokes the other. The archive file is a snapshot
of the journal as it existed *before* the `Archive` state was appended.

### Persistent Journal Association

A source document declares a persistent journal with attributes on its document
element:

```xml
<PonziCoin JRNL="PonziCoin.xml.jrnl"
           STATE_JID="0123456789abcdef">
```

The document element may have any name. `JRNL` contains the journal filename;
relative names are resolved from the source XML file's directory. Appending
`.jrnl` to the complete source filename gives predictable names such as
`PonziCoin.xml.jrnl`, `conf_file.yaml.jrnl`, or `conf_file.json.jrnl`.

Every `XmlDoc` construction path,including wrapping an existing `xmlDocPtr`,
opens and validates a declared journal automatically. Applications such as
`XmlClsEdit.py`, `LicenseIssue`, and future Python utilities do not repeat this
lifecycle logic. A missing or invalid declared journal is reported through the
normal `err`/`XmlCls_LastError()` channel and inhibits mutation while leaving
the source DOM readable.

`STATE_JID` identifies the journal state represented by the saved source DOM.
On save, `XmlCls` stamps a new journal State, writes its JID to the source
document element, saves the source, and then saves the journal. Opening an
existing journal validates this association; an absent, unknown, or stale state
makes the source immutable and reports a warning.

Journal metadata is stored as attributes rather than as a child element so it
does not change application child counts, sibling relationships, deletion
anchors, or move semantics.

### Journal IDs (`JID`)

When journaling is enabled, logical XML nodes participating in transactions are
identified by a persistent hexadecimal `JID` attribute.

```xml
<Item JID="e3e2ebd167168d3c"/>
```

JIDs need only be unique within a journal; they are not intended as globally
unique identifiers. `XmlJrnl` maintains:

```cpp
std::map<std::string, xmlNodePtr> jid_map;
```

A live JID maps directly to its current `xmlNodePtr`. A deleted logical node
remains reserved in the map with a `nullptr` value so retained journal history
cannot accidentally reuse its identity.

`XmlNode::JID()` returns an existing JID or creates and registers one.
`XmlNode::JID(std::string jid)` propagates an existing logical identity to a new
physical `xmlNodePtr`, such as after `parse()` or `Undo()` replaces a node.

`BuildJIDMap()` reconstructs the live map directly with XPath over `//@JID`;
manual DOM traversal is unnecessary.

### Action Model

Journal transactions are represented by a small action hierarchy:

```text
Action
├── ActionModify
├── ActionDelete
├── ActionMove
└── ActionAdd
```

`Action` owns mechanics common to every transaction:

- creation of the `<Change>` node,
- `Type`, `TimeStamp`, and `JID`,
- the initial `<Reversed TimeStamp="" Value="false"/>` state,
- reversal timestamping,
- common `lvl::INFO` conflict reporting.

Each specialization records only the state required by its mutation and
implements its inverse operation.

A typical journal record is:

```xml
<Change Type="Modify"
        TimeStamp="..."
        JID="e3e2ebd167168d3c">
    <Reversed TimeStamp="" Value="false"/>
    ...
</Change>
```

### `ActionModify`

A Modify transaction records the logical node JID, its parent JID, and the
Base64-encoded XML that existed before the modification:

```xml
<Parent JID="..."/>
<Node Encoding="Base64">...</Node>
```

`Undo()` restores the previous serialized state while retaining the same JID.
Because replacement creates a new `xmlNodePtr`, `jid_map` is updated to point to
the restored physical node.

A missing or structurally incompatible parent is treated as a journal conflict,
not a programming error.

### `ActionDelete`

A Deletion transaction records enough structural context to restore the node to
its previous element position:

```xml
<Parent JID="..."/>
<Before JID="..."/>
<After JID="..."/>
<Node Encoding="Base64">...</Node>
```

`Before` and `After` are omitted when the deleted node had no corresponding
element sibling.

Before deletion, the parent and its element children are assigned JIDs. The
deleted node's JID remains reserved with a null live mapping.

`Undo()` validates the recorded parent and sibling relationships before
reinsertion. It supports restoration of middle, first, last, and only-child
nodes. If later transactions have removed or invalidated the required
structural context, the operation returns an INFO-level conflict and leaves the
transaction unreversed.

### `ActionAdd`

An Add transaction records the new logical node JID and its parent JID.

Undoing an Add verifies that the live node still belongs to the recorded parent,
removes it, changes its `jid_map` entry to `nullptr`, and stamps the transaction
as reversed.

### Undo Dispatch

`XmlJrnl::Undo(XmlNode action_node)` is intentionally a dispatcher rather than a
large mutation implementation. It selects the action specialization from the
journal `@Type` and delegates the inverse operation.

The overloads are:

```cpp
void Undo();
void Undo(XmlNode action_node);
void Undo(std::vector<XmlNode> action_nodes);
```

`Undo()` selects the most recent unreversed action in the active release.
The vector overload processes actions in reverse order.

An already reversed action is a no-op.

The `<Reversed>` state is changed only after the DOM operation succeeds:

```xml
<Reversed TimeStamp="2026-..." Value="true"/>
```

A failed or conflicted undo remains:

```xml
<Reversed TimeStamp="" Value="false"/>
```

## Public API Summary

### `XmlDoc`

`XmlDoc` parses and represents one canonical XML DOM, caches its XPath context,
and optionally owns an attached `XmlJrnl`.

Typical operations include:

```cpp
XmlDoc doc("config.xml");

auto nodes = doc.XPath<std::vector<XmlNode>>("/Config/Subsystem");
std::string name = doc.XPath<std::string>("/Config/@Name");

doc.CreateJournal("config.jrnl.xml");
doc.Save();
```

Copy and move operations are disabled so that the canonical DOM association
cannot silently change.

### `XmlNode`

`XmlNode` provides relative XPath queries and mutation methods around an
existing `xmlNodePtr`.

Important operations include:

```cpp
node.XPath<T>(query);
node.XML();
node.parse(xml);
node.AddChild(xml);
node.AddBefore(xml);
node.AddAfter(xml);
node.MoveChild(parent);
node.MoveBefore(sibling);
node.MoveAfter(sibling);
node.Delete();
node.GetPath();
node.JID();
node.JID(jid);
```

When a node belongs to a journal-enabled document, replacement, addition,
movement, and deletion automatically generate the corresponding journal
transaction.

### `XmlJrnl`

Important state and operations include:

```cpp
XmlDoc& source_doc;
std::vector<int> rel_no;
XmlNode active_release;
std::map<std::string, xmlNodePtr> jid_map;

void LogAdd(XmlNode& node);
void LogModify(XmlNode& node, const std::string& oldXML);
void LogDelete(XmlNode& node);

void Undo();
void Undo(XmlNode action_node);
void Undo(std::vector<XmlNode> action_nodes);

void RefreshActiveRelease();
void BuildJIDMap();
std::string JID();
std::string StampState(std::string type, std::string note);
void MarkRelease(std::string note = "");
void Restore(std::string jid);
void ValidateState();
void Archive();
void Prune();
```

## Usage Example

```cpp
XmlDoc doc("config.xml");
HANDLE_ERR(doc.err);

doc.CreateJournal("config.jrnl.xml");
HANDLE_ERR(doc.JRNL->err);

XmlNode subsystem =
    doc.XPath<std::vector<XmlNode>>("/Config/Subsystem[@Name='Cooling']")[0];

std::string name = subsystem.XPath<std::string>("@Name");
int channels = subsystem.XPath<int>("@Channels");

subsystem.AddChild("<Channel Name=\"Return\"/>");
HANDLE_ERR(subsystem.err);
```

The added node is assigned a JID and an Add transaction is written beneath the
active journal release.

## Threading Notes

The current implementation caches one XPath context per `XmlDoc`; operations
against that shared context should therefore be treated as serialized.

A future read-only use case could allow multiple worker threads to share an
immutable `xmlDocPtr` while using independent XPath contexts. A bounded pool of
contexts is one possible implementation if XPath throughput ever justifies the
additional synchronization and lifecycle complexity.

DOM mutation and simultaneous XPath traversal require document-level
synchronization. Internal synchronization is not currently part of the public
`XmlCls` contract.

## Design Rationale

- Explicit error propagation rather than exception-driven control flow.
- XPath-centric navigation instead of manual libxml2 structural traversal.
- Lightweight transient `XmlNode` wrappers.
- Canonical `XmlDoc` identity through libxml2 `_private`.
- Persistent logical node identity through journal-local JIDs.
- Separation of common transaction mechanics from action-specific behavior.
- INFO-level conflicts distinguish incompatible journal history from software
  faults.
- Conflict resolution remains application policy rather than being embedded in
  the XML infrastructure layer.

## Current Validation

The journal implementation has regression coverage for:

- Modify recording and undo.
- JID preservation across node replacement.
- Delete recording and restoration.
- First, middle, last, and only-child deletion undo.
- Parent-deletion conflict detection with `lvl::INFO`.
- Add recording and undo.
- Reversal state and timestamp behavior.
- Move-before, move-after, and move-child recording and undo.
- Named move methods with and without an attached journal.
- Move no-op detection and move-conflict handling.
- State stamping and source/journal state validation.
- Persistent journal metadata and relative journal filenames.

## Notes

`XmlCls` is intended as infrastructure code. It deliberately avoids policy
decisions about logging, UI notifications, and journal conflict resolution.
Those responsibilities belong to the consuming application.