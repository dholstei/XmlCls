/**
 * @file XmlCls.h
 * @brief XPath-centric C++ wrapper for libxml2 with optional mutation journaling.
 *
 * XmlCls provides lightweight XmlDoc and XmlNode wrappers around libxml2.
 * Structural selection is expressed primarily with XPath while mutations are
 * performed through the wrapper methods.  Errors are reported explicitly
 * through Error values rather than exceptions.
 *
 * When journaling is enabled, XmlJrnl assigns persistent JIDs to logical XML
 * nodes and records Add, Modify, and Deletion actions that can subsequently be
 * reversed.  JIDs remain stable even when a mutation replaces the underlying
 * xmlNodePtr.
 */

#pragma once

#include <stdio.h>
#include <map>
#include <ostream>
#include <string>
#include <vector>
#include <libxml/parser.h>
#include <libxml/tree.h>
#include <libxml/xpath.h>
#include <libxml/xpathInternals.h>
#include <libxml/xmlerror.h>
#include <ctime>
#include <random>
#include <cstdint>
#include <optional>
#include <functional>
#include <algorithm>

#include "string.h"

/**
 * @struct Error
 * @brief Explicit error/status state used by XmlCls operations.
 *
 * XmlCls does not throw exceptions for normal library failures.  Methods set an
 * Error value which callers are expected to inspect.  Journal conflicts that
 * are valid consequences of prior transactions are reported at lvl::INFO rather
 * than as implementation errors.
 */
#include "Error.h"
#include "XmlClsVersion.h"

class XmlJrnl;
class XmlNode;

/** Ephemeral element construction descriptor; content is plain text. */
struct XmlElement {
    std::map<std::string, std::string> attributes;
    std::string name;
    std::string content;
};

#ifdef _WIN32
#define UTC_TIME(seconds, result) (gmtime_s((result), (seconds)) == 0)
#else
#define UTC_TIME(seconds, result) (gmtime_r((seconds), (result)) != nullptr)
#endif

static std::string CurrentIsoTimestampUTC()
{
    std::time_t now = std::time(nullptr);
    std::tm tm{};
    if (!UTC_TIME(&now, &tm)) return {};

    char buffer[32]{};
    std::strftime(buffer, sizeof(buffer), "%Y-%m-%dT%H:%M:%SZ", &tm);
    return buffer;
}
#undef UTC_TIME

/**
 * @class XmlDoc
 * @brief Canonical wrapper for one libxml2 document.
 *
 * Each XmlDoc is permanently associated with one xmlDocPtr.  Copy and move
 * operations are disabled so that document identity cannot change during the
 * wrapper lifetime.  The canonical XmlDoc pointer is stored in xmlDoc::_private,
 * allowing transient XmlNode wrappers to recover their owning document and
 * journal without global lookup tables.
 *
 * XmlDoc caches an XPath context for the document and optionally owns an
 * attached XmlJrnl.  Failures are reported through @ref err.
 *
 * @note The current implementation frees the cached XPath context in clear().
 *       The underlying xmlDocPtr is intentionally not freed there at present.
 */
class XmlDoc
{

public:
    /** @brief Return the linked library's version without constructing a document.
     *  @return Borrowed string, valid for the lifetime of the library.
     */
    static const char* Version() noexcept;

    mutable Error err;                          ///< Last error/status reported by this wrapper.
    xmlXPathContextPtr ctxt = nullptr;  ///< Cached XPath context for this DOM.
    XmlJrnl* JRNL = nullptr;            ///< Optional mutation journal attached to this DOM.
    xmlDocPtr const doc;                ///< Immutable identity of the wrapped libxml2 DOM.
    bool immutable = false;             ///< True if journaling is invalid.

    XmlDoc() : doc(nullptr) {}
    XmlDoc(const XmlDoc&) = delete;
    XmlDoc& operator=(const XmlDoc&) = delete;

   /**
    * @brief Attach the canonical wrapper to an existing libxml2 document.
    * @param doc Borrowed document pointer; ownership remains with the caller.
    *
    * xmlDoc::_private is set to this wrapper. If the document element declares
    * a JRNL attribute, the referenced journal is opened and validated
    * automatically.
    */
    XmlDoc(xmlDocPtr doc);

    XmlDoc(XmlDoc&&) = delete;
    XmlDoc& operator=(XmlDoc&&) = delete;

   /**
    * @brief Construct an XmlDoc from a file on disk.
    * @param filename Path to the XML file.
    *
    * On failure, @ref err is populated and the document handle is null. If the
    * document element declares a JRNL attribute, the referenced journal is
    * opened and validated automatically.
    */
    XmlDoc(const char *filename);

   /**
    * @brief Construct an XmlDoc from an XML string, e.g. to create a new document.
    * @param content Complete, well-formed XML document text (one root element).
    *
    * On success, xmlDoc::_private is set to this canonical XmlDoc wrapper. A
    * journal declared by the document element is opened automatically.
    * Whitespace-only text nodes are dropped (XML_PARSE_NOBLANKS), as when reading a file.
    *
    * This is how a new file is started: construct from a minimal string, then
    * give it a filename with Save(const char*):
    * @code
    * XmlDoc doc("<SYW><git_server/><git_user/></SYW>");
    * HANDLE_ERR(doc.err);
    * doc.Save("/home/danny/.syw.xml");     // writes the file and sets the URL
    * HANDLE_ERR(doc.err);
    * doc.Save();                            // later saves go to the same file
    * @endcode
    *
    * @warning The document's URL is initially the placeholder `"noname.xml"`, so
    *          Save() without a filename on a string-constructed document writes
    *          `noname.xml` in the current directory. Call Save(const char*) first.
    *
    * On a parse error @ref err is set and the document handle is null.
    */
    XmlDoc(const std::string content);

   /**
    * @brief Destroy the wrapper and release wrapper-owned resources.
    *
    * The cached XPath context and attached journal are released.  The current
    * implementation intentionally does not call xmlFreeDoc() from clear().
    */
    ~XmlDoc();

   /**
    * @brief Generate XML string representation.
    *
    * @return XML string representation of the document.
    */
    std::string XML(bool canonical = false) const;
    std::string to_string() const { return XML(); }
    explicit operator std::string() const { return XML(); }
    std::ostream& operator<<(std::ostream& os) { return os << XML(); }

    /**
     * @brief Save the document to a filename ("Save As").
     * @param filename Destination path. Existing files are overwritten; the directory must exist.
     *
     * Writes UTF-8 XML, pretty-printed (libxml2 format flag 1) and with an XML declaration.
     * On success the libxml2 document URL is set to @p filename (the previous URL is released)
     * so that a later Save() without arguments writes to the same location. This is also how a
     * document built from a string with XmlDoc(const std::string) gets its first filename.
     *
     * Returns without writing, and without setting @ref err, if the document is null or
     * @p filename is NULL. An immutable document (invalid journal, see @ref immutable) is not
     * written and @ref err is `lvl::WARN` "Source DOM is immutable".
     *
     * @par With a journal
     * If a journal is attached the save is transactional:
     *  1. the file is locked (FileLock),
     *  2. the on-disk STATE_JID must equal this DOM's STATE_JID, otherwise nothing is written and
     *     @ref err is `lvl::WARN` "DOM has changed since it was opened" (another writer saved first),
     *  3. a "Save" state is stamped, the journal is saved and flushed, then the source file is
     *     written and flushed (journal first, so STATE_JID in the source never points at a
     *     state the journal does not contain).
     *
     * Write failures are reported through @ref err (message from libxml2, `data` = filename).
     */
    void Save(const char* filename);

    /**
     * @brief Save the document using its current libxml2 document URL.
     *
     * The URL is the file the document was read from, or the last name given to
     * Save(const char*). Behaves exactly like Save(const char*) with that name.
     * If the document has no URL (or an empty one) the method returns without
     * writing and without setting @ref err. A document constructed from a string
     * has the placeholder URL `"noname.xml"` (see XmlDoc(const std::string)).
     */
    void Save();
    
   /**
    * @brief Evaluate an XPath expression relative to the document.
    * @tparam T Desired C++ result type.
    * @param query XPath expression.
    * @return Result converted to T.
    *
    * Explicit specializations provide std::string, double, int, bool, and
    * std::vector<XmlNode> results.  Node-set results requested as scalar types
    * are converted from the selected node value when exactly one node exists.
    * Errors are reported through @ref err.
    */
    template <typename T> T XPath(std::string query, xmlNodePtr node = nullptr);

    /**
     * @brief Attach an existing journal file to this document.
     * @param filename Journal XML file, resolved relative to the source XML
     *                 file when it is not absolute.
     *
     * Construction already invokes this operation when the document element
     * declares JRNL. Calling it again is harmless and retains the existing
     * journal attachment.
     */
    void OpenJournal(const char* filename);

    /**
     * @brief Create and attach a journal to this document.
     * @param filename Destination journal filename.  The value is stored in
     *                 the document element's JRNL attribute; relative paths
     *                 are resolved from the source XML file for journal I/O.
     * @param XML Optional journal seed XML.  If empty, a default open release
     *            hierarchy is created.
     */
    void CreateJournal(const char* filename, std::string XML = "");

    /**
     * @brief Return the cached XPath context, creating it on first use.
     * @return XPath context associated with this document.
     *
     * The current implementation caches one context per XmlDoc; callers must
     * not assume concurrent evaluations against that same context are safe.
     */
    xmlXPathContextPtr XPathContext();

private:

    void OpenDeclaredJournal();
    void clear() ;
};

/** @brief Borrow the XmlDoc wrapper represented by an XmlCls C handle (not an xmlDocPtr). */
inline XmlDoc* CDoc(void* owner)
{
    return static_cast<XmlDoc*>(owner);
}

struct Child;
struct Before;
struct After;

/**
 * @class XmlNode
 * @brief Lightweight, transient wrapper around an xmlNodePtr.
 *
 * XmlNode does not own the underlying DOM node.  Wrappers may be constructed
 * freely from xmlNodePtr values and often exist only long enough to perform an
 * XPath query or mutation.  The owning XmlDoc is recovered from
 * xmlNodePtr::doc->_private, and any attached XmlJrnl is inherited from it.
 */
class XmlNode
{
private:
    /* data */
public:
    xmlDocPtr doc = nullptr;             ///< Parent libxml2 document.
    xmlNodePtr node = nullptr;           ///< Wrapped libxml2 node.
    mutable Error err;                           ///< Last error/status reported by this wrapper.
    xmlXPathContextPtr ctxt = nullptr;   ///< Borrowed document XPath context.
    XmlJrnl* JRNL = nullptr;             ///< Journal attached to the owning XmlDoc, if any.

    XmlNode() {}

   /**
    * @brief Construct a transient wrapper for an existing libxml2 node.
    * @param node Existing node pointer.
    *
    * The constructor recovers the canonical XmlDoc through doc->_private and
    * inherits its journal association.
    */
    XmlNode(xmlNodePtr node) {
        if (!node) { err = Error{lvl::ERR, "Invalid/NULL node pointer", ""}; return; }
        this->node = node;
        doc = node ? node->doc : nullptr;

        XmlDoc* owner =  doc ? static_cast<XmlDoc*>(doc->_private) : nullptr;

        if (owner) JRNL = owner->JRNL;
        else { err = Error{lvl::ERR, "Node has no associated document", ""}; }
    }
    ~XmlNode(){}
    
   /**
    * @brief Generate XML string representation.
    *
    * @return XML string representation of the node only.
    */
    std::string XML(bool canonical = false) const;
    std::string to_string() const { return XML(); }
    explicit operator std::string() const { return XML(); }
    std::ostream& operator<<(std::ostream& os) { return os << XML(); }

    /**
     * @brief Replace this node, including its attributes and children, with XML parsed from a string.
     * @param XML Replacement node XML: one well-formed element (the root element of @p XML is
     *            used; anything else in the string is ignored). Text must be XML-escaped
     *            (`&amp;`, `&lt;`).
     *
     * The element is parsed in a scratch document, copied into this node's document and swapped
     * in for the old node, which is freed. This wrapper's @ref node is updated to the new node;
     * **any other XmlNode or xmlNodePtr that referred to the old node (or its descendants) is
     * left dangling.** The replacement may have a different name, so this is also the way to
     * change an element's text:
     * @code
     * XmlNode n = doc.XPath<XmlNode>("/SYW/git_user");
     * n.parse("<git_user>dholstei</git_user>");
     * HANDLE_ERR(n.err);
     * @endcode
     * (Attributes alone can be changed with Attributes(std::map).) Unlike reading a file,
     * whitespace-only text nodes inside @p XML are kept.
     *
     * Does nothing if this wrapper holds no node, and fails with @ref err set if the document
     * is immutable (`lvl::WARN` "Source DOM is immutable"), @p XML does not parse, or it has no root element (the error `data` holds the
     * first 200 characters of @p XML).
     *
     * If journaling is enabled, the existing logical node is assigned a JID,
     * the prior XML is recorded as a Modify action, and the same JID is
     * propagated to the replacement xmlNodePtr.
     */
    void parse(std::string XML);

    /** Insert relative to this node; Pos is Child, Before, or After. */
    template<typename Pos> XmlNode Add(const std::string& XML);
    template<typename Pos> XmlNode Add(const XmlElement& element);
    /**
     * @brief Parse XML text and append it as a child of this node.
     * @param XmlStr XML text for the node to insert.
     * @return Wrapper for the inserted node, or an empty XmlNode on error.
     */
    XmlNode AddChild(std::string XmlStr);
    XmlNode AddChild(std::vector<std::string> XmlStrs) {
        XmlNode lastAdded;
        for (const auto& str : XmlStrs) {
            lastAdded = AddChild(str);
            if (lastAdded.err) return XmlNode();
        }
        return lastAdded;
    }

    /**
     * @brief Parse XML text and insert it before this node as a sibling.
     * @param XmlStr XML text for the node to insert.
     * @return Wrapper for the inserted node, or an empty XmlNode on error.
     */
    XmlNode AddBefore(std::string XmlStr);
    XmlNode AddBefore(std::vector<std::string> XmlStrs) {
        XmlNode lastAdded;
        for (const auto& str : XmlStrs) {
            lastAdded = AddBefore(str);
            if (lastAdded.err) return XmlNode();
        }
        return lastAdded;
    }

    /**
     * @brief Parse XML text and insert it after this node as a sibling.
     * @param XmlStr XML text for the node to insert.
     * @return Wrapper for the inserted node, or an empty XmlNode on error.
     */
    XmlNode AddAfter(std::string XmlStr);
    XmlNode AddAfter(std::vector<std::string> XmlStrs) {
        XmlNode lastAdded;
        for (const auto& str : XmlStrs) {
            lastAdded = AddAfter(str);
            if (lastAdded.err) return XmlNode();
        }
        return lastAdded;
    }

    /** Move this node relative to destination; Pos is Child, Before, or After. */
    template<typename Pos> void Move(XmlNode destination);

    void MoveChild(XmlNode parent);
    void MoveBefore(XmlNode sibling);
    void MoveAfter(XmlNode sibling);
    
    /**
     * @brief Remove this node from the XML tree and invalidate this wrapper.
     *
     * With journaling enabled, the parent and all element children of the
     * parent are first assigned JIDs, the Deletion action is recorded, and the
     * deleted node's JID remains reserved in the journal map with a null live
     * node pointer.
     */
    void Delete();

    /**
     * @brief Return libxml2's structural XPath for the current node.
     * @return Path from xmlGetNodePath(), or an empty string for a null node.
     *
     * This path is useful for diagnostics but is not used as persistent journal
     * identity; JID provides that role.
     */
    std::string GetPath() const {
        if (!node) return {};

        xmlChar* path = xmlGetNodePath(node);
        if (!path) return {};

        std::string result(reinterpret_cast<const char*>(path));
        xmlFree(path);
        return result;
    }

    /**
     * @brief Return this node's JID, creating one when journaling requires it.
     * @return Existing or newly assigned journal identity.
     *
     * A newly created JID is registered in XmlJrnl::jid_map.
     */
    std::string JID();

    /**
     * @brief Propagate an existing logical JID to this physical node.
     * @param jid Journal identity to assign.
     *
     * This overload deliberately rebinds the JID map to the current xmlNodePtr;
     * it is used when parse() or Undo() replaces the physical node while
     * preserving logical identity.
     */
    void JID(std::string jid);

    /**
     * @brief Evaluate an XPath expression relative to this node.
     * @tparam T Desired C++ result type.
     * @param query XPath expression.
     * @return Result converted to T.
     *
     * Delegates evaluation to the canonical owning XmlDoc, passing this node as
     * the XPath context node.  This keeps XPath conversion, result validation,
     * and error messages centralized in XmlDoc::XPath<T>().
     *
     * Any Error produced by the owning XmlDoc is copied to this XmlNode and
     * cleared from the owner so node-relative XPath failures do not leave the
     * document in an error state.
     *
     * Structural navigation is intentionally expressed through XPath so that
     * element semantics are not obscured by text, CDATA, or comment nodes.
     */
    template<typename T>
    T XPath(std::string query)
    {
        XmlDoc* owner = doc ? static_cast<XmlDoc*>(doc->_private) : nullptr;

        if (!owner) {
            err = Error{lvl::ERR, "No DOM!", query};
            return T{};
        }

        T ans = owner->XPath<T>(query, node);

        if (owner->err)
            {err = owner->err; owner->err = {};}

        return ans;
    }

    /**
     * @brief Attributes methods.
     * @param attributes XML attributes to set.
     *
     * This overload returns a `std::map<>` containing the current attributes when called without arguments
     * and sets the attributes when called with a map.  If journaling is on, will use the `LogModify()` method
     * to store the original node with attribute values.  Doesn't distinguish between deleted and added attributes.
     */
    std::map<std::string, std::string> Attributes();
    void Attributes(std::map<std::string, std::string> attributes);

private:
    // Pos objects are implementation details, not public mutation arguments.
    template<typename Pos> XmlNode Insert(Pos pos, const std::string& XML);
    template<typename Pos> XmlNode Insert(Pos pos, const XmlElement& element);
    template<typename Pos> void MoveTo(Pos pos);
};

struct Child {
    XmlNode destination;

    Child(XmlNode n) : destination(n) {}

    bool noop(XmlNode& node);
    xmlNodePtr Place(xmlNodePtr node);
};

struct Before {
    XmlNode destination;

    Before(XmlNode n) : destination(n) {}

    bool noop(XmlNode& node);
    xmlNodePtr Place(xmlNodePtr node);
};

struct After {
    XmlNode destination;

    After(XmlNode n) : destination(n) {}

    bool noop(XmlNode& node);
    xmlNodePtr Place(xmlNodePtr node);
};

inline xmlNodePtr PositionNode(const XmlNode& n) { return n.node; }
inline xmlNodePtr PositionNode(xmlNodePtr n) { return n; }

/**
 * @class XmlJrnl
 * @brief Mutation journal permanently associated with one canonical XmlDoc.
 *
 * XmlJrnl is itself an XmlDoc containing a release-oriented journal DOM, while
 * @ref source_doc identifies the separate source DOM being tracked.  The
 * source association is a reference and therefore cannot be rebound.
 *
 * Logical source nodes are identified by persistent hexadecimal JIDs.
 * @ref jid_map maps each reserved JID to its current live xmlNodePtr; a null
 * pointer represents a deleted logical node whose identity remains reserved by
 * retained journal history.
 *
 * Changes are recorded beneath the deepest open Release.  Action records use
 * JIDs and structural relationships (Parent, Before, After) rather than
 * xmlGetNodePath() as durable identity.  Undo conflicts caused by legitimate
 * intervening journal history are reported as lvl::INFO with a "Conflict"
 * message, leaving policy and resolution to the consuming application.
 */
class XmlJrnl : public XmlDoc
{
public:
    /// Numeric path of the active release; e.g. {0,2,1} => Release 0.2.1.
    std::vector<int> rel_no;

    /// Deepest currently open Release node to which changes are appended.
    XmlNode active_release;

    XmlDoc& source_doc;  ///< Canonical source DOM permanently attached to this journal.

    /// Reserved JID -> current live source node; nullptr means logically deleted.
    std::map<std::string, xmlNodePtr> jid_map;

    /// Application-defined XML fragments appended as children of each journal entry.
    /// Examples: <user>...</user>, <email>...</email>, <signature ...>...</signature>.
    std::vector<std::string> user_xml;

    /// Store archive XML; report failure by setting this journal's err.
    std::function<void(std::string name, std::string XML)> archiver;

    /// Archive the complete journal, then prune it only if archiving succeeds.
    void Archive();

    /// Retain only the committed State and reset the active release hierarchy.
    void Prune();


    /**
     * @brief Open an existing journal for a canonical source document.
     * @param source Source XmlDoc whose mutations this journal represents.
     * @param filename Journal XML file.
     *
     * The constructor resolves the active release and indexes all existing JIDs
     * present in the source DOM.
     */
    XmlJrnl(XmlDoc& source, const char *filename);

    /**
     * @brief Construct a journal from XML text for a canonical source document.
     * @param source Source XmlDoc whose mutations this journal represents.
     * @param content Complete journal XML document.
     *
     * The constructor resolves the active release and indexes all existing JIDs
     * present in the source DOM.
     */
    XmlJrnl(XmlDoc& source, const std::string content);

    /**
     * @brief Journals cannot themselves have journals.
     *
     * Disabled to prevent recursively journaling an XmlJrnl.
     */
    void OpenJournal(const char*) = delete;

    /**
     * @brief Journals cannot themselves create journals.
     *
     * Disabled to prevent recursively journaling an XmlJrnl.
     */
    void CreateJournal(const char*, std::string) = delete;

    /**
     * @brief Record addition of a source node.
     * @param added Newly inserted node.
     *
     * Delegates action-specific recording to ActionAdd.  The Change record
     * contains the added node JID and the JID of its parent.
     */
    void LogAdd(XmlNode& added);

    /**
     * @brief Record replacement or modification of a source node.
     * @param node Logical node being modified.
     * @param oldXML Serialized state before replacement.
     *
     * Delegates to ActionModify, which records the node JID, parent JID, and
     * Base64-encoded prior XML required for reversal.
     */
    void LogModify(XmlNode& node, const std::string& oldXML);

    /**
     * @brief Record deletion of a source node before it is unlinked.
     * @param node Node immediately before removal.
     *
     * Delegates to ActionDelete, which records the deleted JID, parent JID,
     * optional immediate element sibling JIDs (Before/After), and Base64-
     * encoded node XML.  These relationships define the structural slot needed
     * for Undo().
     */
    void LogDelete(XmlNode& node);

    /**
     * @brief Undo the most recent unreversed Change in the active release.
     */
    void Undo();

    /**
     * @brief Undo one recorded Change.
     * @param action_node Journal Change node.
     *
     * Dispatches to ActionModify, ActionDelete, or ActionAdd according to
     * its Type attribute.  Already reversed actions return without further work.
     */
    void Undo(XmlNode action_node);

    /**
     * @brief Undo a sequence of actions in reverse order.
     * @param action_nodes Journal Change nodes in journal/document order.
     */
    void Undo(std::vector<XmlNode> action_nodes);

    /**
     * @brief Reapply the next redoable Change in the active release.
     *
     * Redo proceeds in original journal order. A new mutation after Undo
     * retains the reversed history but marks that abandoned branch as no
     * longer redoable.
     */
    void Redo();

    /**
     * @brief Reapply one previously reversed Change.
     * @param action_node Journal Change node.
     */
    void Redo(XmlNode action_node);


    /**
     * @brief Recalculate the currently active Release branch.
     *
     * Searches the journal for the deepest nested Release whose Close
     * attribute is empty, updates @ref active_release to that node, and
     * rebuilds @ref rel_no with its release-number path.
     */
    void RefreshActiveRelease();

    /**
     * @brief Rebuild the live JID index from JID attributes in source_doc.
     *
     * Duplicate JIDs are reported as errors.  XPath is used to obtain all JID
     * attributes without manual DOM traversal.
     */
    void BuildJIDMap();

    /**
     * @brief Generate a JID unique within this journal namespace.
     * @return Unused 16-character hexadecimal JID.
     *
     * Uniqueness is checked only against this journal's jid_map; JIDs are not
     * intended to be globally unique across unrelated documents.
     */
    std::string JID();

    std::string StampState(std::string type, std::string note);

    /** Close the active release and open its next numbered sibling. */
    void MarkRelease(std::string note = "");

    /** Undo all live changes following a named restore-point State. */
    void Restore(std::string jid);

    void ValidateState();

    // std::string ReleaseString() const;

private:
    /**
     * @brief Recursively locate the deepest open Release.
     * @param start Current Release node from which to continue searching.
     * @param path Release-number path accumulated during traversal.
     * @return Deepest open Release reachable from @p start.
     *
     * Each visited Release Number is appended to @p path.  When no further
     * open child Release exists, the current node is returned.
     */
    XmlNode FindActiveRelease(XmlNode start, std::vector<int>& path);
};

/**
 * @struct Action
 * @brief Base class for a journal Change transaction.
 *
 * Action owns behavior common to every transaction type: creation of the
 * Change element shell, Type, JID, and TimeStamp attributes, reversal state, common
 * conflict reporting, and reversal stamping.  Derived classes contribute only
 * their action-specific payload and inverse DOM operation.
 */
struct Action {
    XmlJrnl& jrnl;             ///< Journal/source context for this action.
    XmlNode action_node;       ///< Change node in the journal DOM.
    mutable Error err;      ///< Action-local error or INFO conflict status.

    std::string type;          ///< Change Type attribute supplied by the specialization.
    std::string jid;           ///< Logical source-node JID supplied by the specialization.

    Action(XmlJrnl& j) : jrnl(j) {}
    Action(XmlJrnl& j, XmlNode action) : jrnl(j), action_node(action) {}

    virtual ~Action() = default;

    /**
     * @brief Apply the inverse of this action to the source DOM.
     */
    virtual void Undo() = 0;

    /** Reapply this action after a successful Undo(). */
    virtual void Redo() = 0;

    /**
     * @brief Create the common journal Change node.
     *
     * Derived Record() implementations set @ref type and @ref jid before
     * calling this method, then append their action-specific child nodes.
     */
    void Record()
    {
        if (type.empty() || jid.empty()) {
            err = Error{lvl::ERR, "Cannot record journal action: Type or JID is missing", ""};
            return;
        }

        /* A new edit abandons, but does not erase, the previous redo branch. */
        auto abandoned = jrnl.active_release.XPath<std::vector<XmlNode>>(
            "./Change/Reversed[not(@Abandoned)]"
        );
        if (jrnl.active_release.err) {
            err = jrnl.active_release.err;
            return;
        }
        for (auto& reversed : abandoned)
            xmlSetProp(reversed.node, BAD_CAST "Abandoned", BAD_CAST "true");

        std::string xml =
            "\n<Change Type=\"" + type + "\""
            " TimeStamp=\"" + CurrentIsoTimestampUTC() + "\""
            " JID=\"" + jid + "\">"
            "</Change>\n";

        action_node = jrnl.active_release.AddChild(xml);

        if (action_node.err)
            { err = action_node.err; action_node.err = {}; return; }

        for (const auto& user : jrnl.user_xml) {
            action_node.AddChild(user);
            if (action_node.err) { err = action_node.err; action_node.err = {}; return; }
        }
    }

protected:
    /** Mark a successfully undone action as reversed and timestamp it. */
    void ReverseStamp();

    /** Mark a successfully redone action live and remove its reverse timestamp. */
    void ForwardStamp();

    /**
     * @brief Report a legitimate journal-history conflict.
     * @param msg Human-readable conflict description.
     * @param cause Journal node that best identifies the precipitating action.
     *
     * Conflicts are lvl::INFO because they represent incompatible transaction
     * history rather than a library/programming failure.
     */
    void Conflict(const std::string& msg, XmlNode cause)
    {
        err = Error{lvl::INFO, "Conflict: " + msg, cause.node ? cause.GetPath() : action_node.GetPath()};
    }
};

/**
 * @struct ActionModify
 * @brief Journal action for replacement/modification of one logical node.
 *
 * Record() stores the parent JID and the Base64-encoded prior node XML.
 * Undo() restores that prior XML while preserving the logical JID and updating
 * jid_map to the replacement xmlNodePtr.
 */
struct ActionModify : public Action {
    XmlNode node;              ///< Live source node while recording.
    std::string oldXML;        ///< Serialized state prior to modification.

    ActionModify(XmlJrnl& j, XmlNode n, const std::string& old);
    ActionModify(XmlJrnl& j, XmlNode action);

    void Record();
    void Undo() override;
    void Redo() override;
};

/**
 * @struct ActionDelete
 * @brief Journal action for removal and structural restoration of a node.
 *
 * Record() stores Parent plus optional Before/After element-sibling JIDs and
 * the serialized deleted node.  Undo() validates that structural slot before
 * reinsertion; incompatible intervening changes are reported as INFO conflicts.
 */
struct ActionDelete : public Action {
    XmlNode node;              ///< Live source node while recording.

    ActionDelete(XmlJrnl& j, XmlNode n);
    ActionDelete(XmlJrnl& j, XmlNode action, bool);

    void Record();
    void Undo() override;
    void Redo() override;
};

/**
 * @struct ActionAdd
 * @brief Journal action for insertion of a new logical node.
 *
 * Record() stores the added JID and parent JID.  Undo() removes the live node
 * when it still belongs to the recorded parent, leaves the JID reserved with a
 * null mapping, and stamps the Change reversed.
 */
struct ActionAdd : public Action {
    XmlNode node;              ///< Live source node while recording.

    ActionAdd(XmlJrnl& j, XmlNode n);
    ActionAdd(XmlJrnl& j, XmlNode action, bool);

    void Record();
    void Undo() override;
    void Redo() override;
};

/**
 * @struct ActionMove
 * @brief Journal action for moving a logical node.
 *
 * Record() stores the moved JID and parent JID.  Undo() moves the node back
 * to its original position, leaves the JID reserved with a null mapping, and
 * stamps the Change reversed.
 */
struct ActionMove : public Action {
    XmlNode node;

    std::string from_parent;
    std::string from_before;
    std::string from_after;

    ActionMove(XmlJrnl& j, XmlNode n);
    ActionMove(XmlJrnl& j, XmlNode action, bool);

    void Record();
    void Undo() override;
    void Redo() override;
};
