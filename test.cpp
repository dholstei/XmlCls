/**
 * @file test.cpp
 * @brief Smoke/regression tests for XmlCls.h / XmlCls.cpp.
 *
 * Build example:
 * @code
 * g++ -std=c++17 -Wall -Wextra -pedantic \
 *     test.cpp XmlCls.cpp base64.cpp \
 *     $(pkg-config --cflags --libs libxml-2.0) \
 *     -o test_xmlcls
 * ./test_xmlcls
 * @endcode
 *
 * These tests exercise the DOM mutation methods:
 * XmlNode::AddChild(), AddBefore(), AddAfter(), parse(), Delete(), and the
 * journal-aware XmlNode behavior. Tests create journals explicitly, then verify
 * that reopening or attaching a source DOM honors its JRNL declaration without
 * requiring an application-level OpenJournal() call.
 */

#include "XmlCls.h"
#include "base64.h"

#include <cstdlib>
#include <cstdio>
#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

namespace {

int failures = 0;
int passes   = 0;

void pass(const char* expr, const char* file, int line)
{
    std::cout << "SUCCESS: " << file << ':' << line << ": " << expr << '\n';
    ++passes;
}

void fail(const char* expr, const char* file, int line)
{
    std::cerr << "FAIL: " << file << ':' << line << ": " << expr << '\n';
    ++failures;
}

#define CHECK(expr) \
    do { \
        if (expr) pass(#expr, __FILE__, __LINE__); \
        else      fail(#expr, __FILE__, __LINE__); \
    } while (0)

#define CHECK_EQ(actual, expected) \
    do { \
        const auto a_ = (actual); \
        const auto e_ = (expected); \
        std::ostringstream oss_; \
        oss_ << #actual " == " #expected \
             << " [actual='" << a_ << "', expected='" << e_ << "']"; \
        if (a_ == e_) pass(oss_.str().c_str(), __FILE__, __LINE__); \
        else { \
            std::cerr << "FAIL: " << __FILE__ << ':' << __LINE__ \
                      << ": " << oss_.str() << '\n'; \
            ++failures; \
        } \
    } while (0)

void print_error(const char* where, const Error& err)
{
    if (!err) return;
    std::cerr << where << ": " << err.msg << " [" << err.data << "]\n";
}

void banner(const std::string& title)
{
    std::cout << "\n========== " << title << " ==========\n";
}

void print_xml(const std::string& label, const XmlDoc& doc)
{
    std::cout << "\n--- " << label << " ---\n";
    std::cout << doc.XML() << '\n';
}

void print_xml(const std::string& label, const XmlDoc* doc)
{
    std::cout << "\n--- " << label << " ---\n";
    if (doc) std::cout << doc->XML() << '\n';
    else     std::cout << "<no journal open>\n";
}

std::vector<XmlNode> require_nodes(XmlDoc& doc, const std::string& xpath)
{
    auto nodes = doc.XPath<std::vector<XmlNode>>(xpath);
    print_error(xpath.c_str(), doc.err);
    CHECK(!doc.err);
    CHECK(!nodes.empty());
    return nodes;
}

void test_document_xpath()
{
    banner("document XPath");

    static const std::string xml =
        "<Root>"
        "  <Item Name=\"alpha\" Value=\"10\">A</Item>"
        "  <Item Name=\"beta\"  Value=\"20\">B</Item>"
        "</Root>";

    XmlDoc doc(xml);
    CHECK(!doc.err);
    print_xml("source XML", doc);

    CHECK_EQ(doc.XPath<std::string>("/Root/Item[@Name='alpha']"), std::string("A"));
    CHECK_EQ(doc.XPath<int>("count(/Root/Item)"), 2);
    CHECK_EQ(doc.XPath<double>("/Root/Item[@Name='beta']/@Value"), 20.0);
    CHECK_EQ(doc.XPath<bool>("/Root/Item[@Name='beta']"), true);

    auto items = doc.XPath<std::vector<XmlNode>>("/Root/Item");
    CHECK_EQ(items.size(), std::size_t{2});
}

void test_add_child_before_after_and_vectors()
{
    banner("AddChild / AddBefore / AddAfter / vector overloads");

    XmlDoc doc(std::string("<Root><A id=\"1\"/></Root>"));
    CHECK(!doc.err);
    print_xml("before mutations", doc);

    auto root = require_nodes(doc, "/Root")[0];
    XmlNode b = root.AddChild("<B id=\"2\"><Leaf>ok</Leaf></B>");
    print_xml("after AddChild(<B...>)", doc);
    CHECK(b.node != nullptr);
    CHECK_EQ(doc.XPath<int>("count(/Root/B)"), 1);
    CHECK_EQ(b.XPath<std::string>("./Leaf"), std::string("ok"));

    auto a = require_nodes(doc, "/Root/A")[0];
    XmlNode before = a.AddBefore("<Before/>");
    print_xml("after AddBefore(<Before/>)", doc);
    CHECK(before.node != nullptr);
    CHECK_EQ(doc.XPath<std::string>("name(/Root/*[1])"), std::string("Before"));

    XmlNode after = a.AddAfter("<After/>");
    print_xml("after AddAfter(<After/>)", doc);
    CHECK(after.node != nullptr);
    CHECK_EQ(doc.XPath<std::string>("name(/Root/A/following-sibling::*[1])"), std::string("After"));

    root.AddChild(std::vector<std::string>{"<C/>", "<D/>"});
    print_xml("after AddChild(vector{<C/>, <D/>})", doc);
    CHECK_EQ(doc.XPath<int>("count(/Root/C | /Root/D)"), 2);
}

void test_node_attributes()
{
    banner("XmlNode::Attributes without journal");

    XmlDoc doc(std::string("<Root><Item Keep=\"old\" Remove=\"yes\">text<Child/></Item></Root>"));
    CHECK(!doc.err);

    XmlNode item = require_nodes(doc, "/Root/Item")[0];
    const std::map<std::string, std::string> original{{"Keep", "old"}, {"Remove", "yes"}};

    CHECK(item.Attributes() == original);
    CHECK(!item.err);

    // A setter call replaces the entire attribute map: update, add, and remove.
    const std::map<std::string, std::string> replacement{{"Keep", "new"}, {"Added", "value"}};
    item.Attributes(replacement);
    print_error("Attributes(replacement)", item.err);
    CHECK(!item.err);
    CHECK(item.Attributes() == replacement);
    CHECK(!item.err);
    CHECK_EQ(doc.XPath<std::string>("/Root/Item/@Keep"), std::string("new"));
    CHECK_EQ(doc.XPath<int>("count(/Root/Item/@Remove)"), 0);
    CHECK_EQ(doc.XPath<std::string>("/Root/Item/@Added"), std::string("value"));

    // Reject malformed names without partially replacing valid attributes.
    for (const char* invalid : {"Bad Name", "bad:prefix", ""}) {
        item.Attributes({{invalid, "invalid"}});
        CHECK(item.err);
        CHECK_EQ(item.err.data, std::string(invalid));
        CHECK(item.Attributes() == replacement);
        CHECK(!item.err);
    }

    // Replacing with an empty map removes every attribute, not node content.
    item.Attributes({});
    CHECK(!item.err);
    CHECK(item.Attributes().empty());
    CHECK(!item.err);
    CHECK_EQ(doc.XPath<std::string>("/Root/Item/text()"), std::string("text"));
    CHECK_EQ(doc.XPath<int>("count(/Root/Item/Child)"), 1);
}

void test_journal_attributes()
{
    banner("XmlNode::Attributes with journal / Modify / Undo / Redo");

    const char* path = "/tmp/xmlcls_test_attributes.jrnl.xml";
    std::remove(path);

    XmlDoc doc(std::string("<Root><Item Keep=\"old\" Remove=\"yes\">content<Child/></Item></Root>"));
    CHECK(!doc.err);
    doc.CreateJournal(path);
    CHECK(doc.JRNL != nullptr);
    if (!doc.JRNL) return;
    CHECK(!doc.JRNL->err);

    XmlNode item = require_nodes(doc, "/Root/Item")[0];
    const std::map<std::string, std::string> replacement{{"Keep", "new"}, {"Added", "value"}};

    item.Attributes(replacement);
    print_error("journaled Attributes(replacement)", item.err);
    CHECK(!item.err);
    CHECK(!doc.JRNL->err);

    const std::string jid = item.XPath<std::string>("@JID");
    CHECK(!jid.empty());
    CHECK(doc.JRNL->jid_map[jid] == item.node);
    auto updated = item.Attributes();
    CHECK(!item.err);
    CHECK_EQ(updated.size(), std::size_t{3});
    CHECK_EQ(updated["JID"], jid);
    CHECK_EQ(updated["Keep"], std::string("new"));
    CHECK_EQ(updated["Added"], std::string("value"));
    CHECK_EQ(doc.XPath<int>("count(/Root/Item/@Remove)"), 0);

    // Invalid input must neither mutate the node nor create a journal action.
    item.Attributes({{"Bad Name", "invalid"}});
    CHECK(item.err);
    CHECK_EQ(item.err.data, std::string("Bad Name"));
    CHECK(item.Attributes() == updated);
    CHECK(!item.err);
    CHECK_EQ(doc.JRNL->XPath<int>("count(//Change[@Type='Modify'])"), 1);
    CHECK(doc.JRNL->jid_map[jid] == item.node);

    // Exactly one Modify record, preserving the complete pre-edit node.
    CHECK_EQ(doc.JRNL->XPath<int>("count(//Change[@Type='Modify'])"), 1);
    auto changes = doc.JRNL->active_release.XPath<std::vector<XmlNode>>("./Change[last()]");
    CHECK_EQ(changes.size(), std::size_t{1});
    if (changes.empty()) { std::remove(path); return; }
    XmlNode change = changes[0];
    CHECK_EQ(change.XPath<std::string>("@Type"), std::string("Modify"));
    CHECK_EQ(change.XPath<std::string>("@JID"), jid);

    const std::string oldXML = base64_decode(change.XPath<std::string>("./Node"));
    CHECK(oldXML.find("Keep=\"old\"") != std::string::npos);
    CHECK(oldXML.find("Remove=\"yes\"") != std::string::npos);
    CHECK(oldXML.find("Added=\"value\"") == std::string::npos);

    // Undo replaces the physical node. Fetch a new XmlNode before checking.
    doc.JRNL->Undo(change);
    print_error("Undo(Attributes)", doc.JRNL->err);
    CHECK(!doc.JRNL->err);
    XmlNode restored = require_nodes(doc, "/Root/Item")[0];
    auto after_undo = restored.Attributes();
    CHECK(!restored.err);
    CHECK_EQ(after_undo["JID"], jid);
    CHECK(doc.JRNL->jid_map[jid] == restored.node);
    CHECK_EQ(after_undo["Keep"], std::string("old"));
    CHECK_EQ(after_undo["Remove"], std::string("yes"));
    CHECK_EQ(doc.XPath<int>("count(/Root/Item/@Added)"), 0);
    CHECK_EQ(doc.XPath<std::string>("/Root/Item/Child/.."), std::string("content"));
    CHECK(change.XPath<bool>("./Reversed"));

    doc.JRNL->Redo();
    print_error("Redo(Attributes)", doc.JRNL->err);
    CHECK(!doc.JRNL->err);
    XmlNode redone = require_nodes(doc, "/Root/Item")[0];
    auto after_redo = redone.Attributes();
    CHECK(!redone.err);
    CHECK_EQ(after_redo["JID"], jid);
    CHECK(doc.JRNL->jid_map[jid] == redone.node);
    CHECK_EQ(after_redo["Keep"], std::string("new"));
    CHECK_EQ(after_redo["Added"], std::string("value"));
    CHECK_EQ(doc.XPath<int>("count(/Root/Item/@Remove)"), 0);

    // The caller determines whether attributes are dirty; every setter call logs.
    redone.Attributes(replacement);
    CHECK(!redone.err);
    CHECK_EQ(doc.JRNL->XPath<int>("count(//Change[@Type='Modify'])"), 2);

    // The JID is retained even when absent from an empty replacement map.
    redone.Attributes({});
    CHECK(!redone.err);
    auto after_clear = redone.Attributes();
    CHECK(!redone.err);
    CHECK_EQ(after_clear.size(), std::size_t{1});
    CHECK_EQ(after_clear["JID"], jid);
    CHECK_EQ(doc.JRNL->XPath<int>("count(//Change[@Type='Modify'])"), 3);

    std::remove(path);
}

void test_parse_replace_node()
{
    banner("parse replace node");

    XmlDoc doc(std::string("<Root><Old id=\"1\">old</Old><Tail/></Root>"));
    CHECK(!doc.err);
    print_xml("before parse()", doc);

    auto old = require_nodes(doc, "/Root/Old")[0];
    old.parse(std::string("<New id=\"2\">new</New>"));
    print_xml("after parse(<New...>)", doc);
    print_error("parse", old.err);
    CHECK(!old.err);
    CHECK(old.node != nullptr);

    CHECK_EQ(doc.XPath<int>("count(/Root/Old)"), 0);
    CHECK_EQ(doc.XPath<int>("count(/Root/New)"), 1);
    CHECK_EQ(doc.XPath<std::string>("/Root/New"), std::string("new"));
    CHECK_EQ(doc.XPath<std::string>("name(/Root/*[1])"), std::string("New"));
    CHECK_EQ(doc.XPath<std::string>("name(/Root/*[2])"), std::string("Tail"));
}

void test_malformed_xml_mutations()
{
    banner("malformed XML mutation regression");

    const std::string invalid = "<First/><threads short_arg=\"-t\">0</threads>";
    XmlDoc doc(std::string("<Root><Original/></Root>"));
    CHECK(!doc.err);
    if (doc.err) return;

    auto root = require_nodes(doc, "/Root")[0];
    auto original = require_nodes(doc, "/Root/Original")[0];
    const std::string before = doc.XML();

    // Paste: reject multiple top-level elements without modifying the DOM.
    XmlNode added = root.AddChild(invalid);
    CHECK(added.node == nullptr);
    CHECK(root.err);
    print_error("AddChild(invalid)", root.err);
    CHECK_EQ(doc.XML(), before);

    // Direct edit: reject the same input without replacing the node.
    doc.err = {};
    original.parse(invalid);
    CHECK(original.err);
    print_error("parse(invalid)", original.err);
    CHECK_EQ(doc.XML(), before);
    CHECK_EQ(doc.XPath<int>("count(/Root/Original)"), 1);
}

void test_delete_node()
{
    banner("Delete node");

    XmlDoc doc(std::string("<Root><A/><B/><C/></Root>"));
    CHECK(!doc.err);
    print_xml("before Delete()", doc);

    auto b = require_nodes(doc, "/Root/B")[0];
    b.Delete();
    print_xml("after Delete(/Root/B)", doc);

    CHECK(b.node == nullptr);
    CHECK(b.doc == nullptr);
    CHECK_EQ(doc.XPath<int>("count(/Root/B)"), 0);
    CHECK_EQ(doc.XPath<int>("count(/Root/*)"), 2);
}

void test_save_and_reload()
{
    banner("Save and reload");

    const char* path = "/tmp/xmlcls_test_save.xml";

    XmlDoc doc(std::string("<Root><A>saved</A></Root>"));
    CHECK(!doc.err);
    print_xml("before Save(path)", doc);

    doc.Save(path);
    print_error("Save(path)", doc.err);
    CHECK(!doc.err);

    auto root = require_nodes(doc, "/Root")[0];
    root.AddChild("<B>added</B>");
    print_xml("after AddChild(<B>added</B>), before Save()", doc);

    doc.Save();
    print_error("Save()", doc.err);
    CHECK(!doc.err);

    XmlDoc reloaded(path);
    CHECK(!reloaded.err);
    print_xml("reloaded XML", reloaded);
    CHECK_EQ(reloaded.XPath<std::string>("/Root/A"), std::string("saved"));
    CHECK_EQ(reloaded.XPath<std::string>("/Root/B"), std::string("added"));

    std::remove(path);
}

void test_xmljrnl_constructor_and_active_release()
{
    banner("XmlJrnl constructor / source DOM / active Release / JID map");

    static const std::string source_xml =
        "<Root JID=\"1234567890abcdef\">"
        "  <A JID=\"aaaaaaaaaaaaaaaa\"/>"
        "  <B JID=\"bbbbbbbbbbbbbbbb\"/>"
        "</Root>";

    static const std::string journal_xml =
        "<JRNL>"
        "  <Release Number=\"0\" Open=\"2026-01-01T00:00:00Z\" Close=\"\">"
        "    <Release Number=\"1\" Open=\"2026-01-01T00:00:00Z\" Close=\"\">"
        "    </Release>"
        "  </Release>"
        "</JRNL>";

    XmlDoc source(source_xml);
    CHECK(!source.err);

    XmlJrnl journal(source, journal_xml);
    CHECK(!journal.err);

    /*
     * XmlJrnl is permanently associated with its canonical source DOM.
     */
    CHECK(&journal.source_doc == &source);

    /*
     * Constructor should have resolved the active Release.
     */
    CHECK(journal.active_release.node != nullptr);
    CHECK_EQ(journal.rel_no.size(), std::size_t{2});
    CHECK_EQ(journal.rel_no[0], 0);
    CHECK_EQ(journal.rel_no[1], 1);
    CHECK_EQ(journal.active_release.XPath<int>("@Number"), 1);

    /*
     * Constructor should also have indexed all existing source-document JIDs.
     * jid_map values are the @JID attribute nodes themselves.
     */
    CHECK_EQ(journal.jid_map.size(), std::size_t{3});

    CHECK(journal.jid_map.find("1234567890abcdef") != journal.jid_map.end());
    CHECK(journal.jid_map.find("aaaaaaaaaaaaaaaa") != journal.jid_map.end());
    CHECK(journal.jid_map.find("bbbbbbbbbbbbbbbb") != journal.jid_map.end());

    /*
     * Verify that the map points into the source DOM, not the journal DOM.
     */
    for (const auto& [jid, node] : journal.jid_map) {
        CHECK(node != nullptr);
        CHECK(node->doc == source.doc);
    }
}

void test_journal_aware_mutations()
{
    banner("journal-aware XmlNode mutations");

    const char* path = "/tmp/xmlcls_test.jrnl.xml";

    XmlDoc doc(std::string("<Root><A/></Root>"));
    CHECK(!doc.err);

    // Journaling is an explicit, immediate post-construction opt-in.
    doc.CreateJournal(path);
    CHECK(doc.JRNL != nullptr);

    if (doc.JRNL) {
        doc.JRNL->RefreshActiveRelease();
        CHECK(doc.JRNL->active_release.node != nullptr);
        CHECK_EQ(doc.JRNL->rel_no.size(), std::size_t{2});
        CHECK_EQ(doc.JRNL->rel_no[0], 0);
        CHECK_EQ(doc.JRNL->rel_no[1], 1);
    }

    print_xml("source before journal-aware mutations", doc);
    print_xml("journal before journal-aware mutations", doc.JRNL);

    auto root = require_nodes(doc, "/Root")[0];
    CHECK(root.JRNL == doc.JRNL);

    XmlNode b = root.AddChild("<B/>");
    print_xml("source after root.AddChild(<B/>)", doc);
    print_xml("journal after automatic Add log", doc.JRNL);
    CHECK(b.node != nullptr);
    CHECK(b.JRNL == doc.JRNL);

    b.parse("<B changed=\"true\"/>");
    print_xml("source after b.parse(<B changed=\"true\"/>)", doc);
    print_xml("journal after automatic Modify log", doc.JRNL);
    CHECK(b.node != nullptr);
    CHECK(b.JRNL == doc.JRNL);

    b.Delete();
    print_xml("source after b.Delete()", doc);
    print_xml("journal after automatic Deletion log", doc.JRNL);
    CHECK(b.node == nullptr);
    CHECK(b.doc == nullptr);

    CHECK(doc.JRNL != nullptr);
    doc.JRNL->Save(path);

    XmlDoc journal(path);
    CHECK(!journal.err);
    print_xml("journal reloaded from disk", journal);

    // Changes belong under the deepest open Release, not directly under /JRNL.
    CHECK_EQ(journal.XPath<int>("count(/JRNL/Change)"), 0);
    CHECK_EQ(journal.XPath<int>("count(/JRNL/Release/Release/Change)"), 3);

    CHECK_EQ(journal.XPath<std::string>("/JRNL/Release/Release/Change[1]/@Type"), std::string("Add"));
    CHECK_EQ(journal.XPath<std::string>("/JRNL/Release/Release/Change[2]/@Type"), std::string("Modify"));
    CHECK_EQ(journal.XPath<std::string>("/JRNL/Release/Release/Change[3]/@Type"), std::string("Deletion"));

    // Journal entries should carry a timestamp attribute on <Change>,
    // not an empty child node such as <TimeStamp/>.
    CHECK_EQ(journal.XPath<int>("count(//Change/TimeStamp)"), 0);
    CHECK_EQ(journal.XPath<int>("count(//Change[@TimeStamp and string-length(@TimeStamp) > 0])"), 3);
    CHECK_EQ(journal.XPath<bool>("//Change[2][@Type='Modify'][@TimeStamp]"), true);

    const std::string modifyTimestamp =
        journal.XPath<std::string>("//Change[2]/@TimeStamp");
    CHECK(!modifyTimestamp.empty());
    CHECK(modifyTimestamp.find('T') != std::string::npos);
    CHECK(modifyTimestamp.back() == 'Z');

    std::remove(path);
}

void test_journal_log_modify_jid()
{
    banner("XmlJrnl::LogModify JID");

    static const std::string source_xml =
        "<Root>"
        "  <A JID=\"0123456789abcdef\">old A</A>"
        "  <B>old B</B>"
        "</Root>";

    XmlDoc doc(source_xml);
    CHECK(!doc.err);

    doc.CreateJournal("/tmp/xmlcls_test_jid.jrnl.xml");
    CHECK(doc.JRNL != nullptr);
    CHECK(!doc.JRNL->err);

    XmlJrnl& journal = *doc.JRNL;

    /*
     * ------------------------------------------------------------
     * Existing JID
     * ------------------------------------------------------------
     */
    XmlNode a = require_nodes(doc, "/Root/A")[0];

    CHECK_EQ(a.XPath<std::string>("@JID"),
             std::string("0123456789abcdef"));

    journal.LogModify(a, a.XML());

    print_error("LogModify(A)", journal.err);
    CHECK(!journal.err);

    /*
     * Existing JID must remain unchanged and map to A itself.
     */
    CHECK_EQ(a.XPath<std::string>("@JID"),
             std::string("0123456789abcdef"));

    auto ait = journal.jid_map.find("0123456789abcdef");

    CHECK(ait != journal.jid_map.end());

    if (ait != journal.jid_map.end())
        CHECK(ait->second == a.node);

    /*
     * Change record must identify the transaction by @JID.
     */
    CHECK_EQ(
        journal.active_release.XPath<std::string>(
            "./Change[1]/@JID"),
        std::string("0123456789abcdef")
    );

    /*
     * ------------------------------------------------------------
     * Newly assigned JID
     * ------------------------------------------------------------
     */
    XmlNode b = require_nodes(doc, "/Root/B")[0];

    CHECK_EQ(
        b.XPath<std::vector<XmlNode>>("./@JID").size(),
        std::size_t{0}
    );

    journal.LogModify(b, b.XML());

    print_error("LogModify(B)", journal.err);
    CHECK(!journal.err);

    /*
     * LogModify() must assign B a JID.
     */
    std::string new_jid = b.XPath<std::string>("@JID");

    CHECK(!new_jid.empty());
    CHECK_EQ(new_jid.size(), std::size_t{16});
    CHECK(new_jid != "0123456789abcdef");

    /*
     * Newly created JID must also be indexed to B itself.
     */
    auto bit = journal.jid_map.find(new_jid);

    CHECK(bit != journal.jid_map.end());

    if (bit != journal.jid_map.end())
        CHECK(bit->second == b.node);

    /*
     * The second journal transaction must carry exactly B's new JID
     * as an attribute of Change.
     */
    CHECK_EQ(
        journal.active_release.XPath<std::string>(
            "./Change[2]/@JID"),
        new_jid
    );

    CHECK_EQ(
        journal.active_release.XPath<int>(
            "count(./Change)"),
        2
    );

    print_xml("source after JID tests", doc);
    print_xml("journal after JID tests", doc.JRNL);

    std::remove("/tmp/xmlcls_test_jid.jrnl.xml");
}

void test_journal_undo_modify()
{
    banner("XmlJrnl::Undo Modify");

    const char* path = "/tmp/xmlcls_test_undo_modify.jrnl.xml";

    XmlDoc doc( std::string( "<Root>" "  <A>original</A>" "</Root>" ) );

    CHECK(!doc.err);

    doc.CreateJournal(path);
    CHECK(doc.JRNL != nullptr);
    CHECK(!doc.JRNL->err);

    XmlNode a = doc.XPath<std::vector<XmlNode>>("/Root/A")[0];

    CHECK(!a.XPath<bool>("./@JID"));

    /*
     * parse() should cause LogModify() to assign a JID and preserve
     * that identity on the replacement node.
     */
    a.parse("<A changed=\"true\">modified</A>");

    CHECK(!a.err);
    CHECK(!doc.JRNL->err);

    CHECK_EQ( a.XPath<std::string>("."), std::string("modified") );
    CHECK_EQ( a.XPath<std::string>("@changed"), std::string("true") );

    const std::string jid = a.XPath<std::string>("@JID");

    CHECK(!jid.empty());
    CHECK_EQ(jid.size(), std::size_t{16});

    auto it = doc.JRNL->jid_map.find(jid);

    CHECK(it != doc.JRNL->jid_map.end());

    if (it != doc.JRNL->jid_map.end())
        CHECK(it->second == a.node);

    /*
     * Verify the journal transaction.
     */
    auto NL = doc.JRNL->active_release.XPath<std::vector<XmlNode>>("./Change[last()]");
    XmlNode change = NL.size() > 0 ? NL[0] : XmlNode();

    CHECK_EQ( change.XPath<std::string>("@Type"), std::string("Modify") );
    CHECK_EQ( change.XPath<std::string>("@JID"), jid );
    CHECK(!change.XPath<bool>("./Reversed"));

    /*
     * Undo the specific Modify transaction.
     */
    doc.JRNL->Undo(change);

    CHECK(!doc.JRNL->err);

    /*
     * Undo replaces the physical xmlNodePtr, so fetch the node again.
     */
    XmlNode restored = doc.XPath<std::vector<XmlNode>>("/Root/A")[0];

    CHECK_EQ( restored.XPath<std::string>("."), std::string("original") );
    CHECK(!restored.XPath<bool>("./@changed"));

    /*
     * Logical identity must survive the round trip.
     */
    CHECK_EQ( restored.XPath<std::string>("@JID"), jid );

    auto restored_it = doc.JRNL->jid_map.find(jid);

    CHECK(restored_it != doc.JRNL->jid_map.end());

    if (restored_it != doc.JRNL->jid_map.end())
        CHECK(restored_it->second == restored.node);

    /*
     * Journal transaction remains, but is marked reversed.
     */
    CHECK(change.XPath<bool>("./Reversed"));

    const std::string reversed_ts = change.XPath<std::string>("./Reversed/@TimeStamp");

    CHECK(!reversed_ts.empty());
    CHECK(reversed_ts.find('T') != std::string::npos);
    CHECK(reversed_ts.back() == 'Z');

    std::remove(path);
}

void test_journal_delete()
{
    banner("XmlNode::Delete with journal");

    const char* path = "/tmp/xmlcls_test_delete.jrnl.xml";

    XmlDoc doc(std::string(
        "<Root>"
        "  <A/>"
        "  <B>delete me</B>"
        "  <C/>"
        "</Root>"
    ));

    CHECK(!doc.err);

    doc.CreateJournal(path);
    CHECK(doc.JRNL != nullptr);
    CHECK(!doc.JRNL->err);

    XmlNode root = doc.XPath<std::vector<XmlNode>>("/Root")[0];
    XmlNode a = doc.XPath<std::vector<XmlNode>>("/Root/A")[0];
    XmlNode b = doc.XPath<std::vector<XmlNode>>("/Root/B")[0];
    XmlNode c = doc.XPath<std::vector<XmlNode>>("/Root/C")[0];

    /*
     * None of these should require a JID before Delete().
     */
    CHECK(!root.XPath<bool>("./@JID"));
    CHECK(!a.XPath<bool>("./@JID"));
    CHECK(!b.XPath<bool>("./@JID"));
    CHECK(!c.XPath<bool>("./@JID"));

    /*
     * Delete() should assign JIDs to the parent and all siblings/children
     * before LogDelete() records the transaction.
     */
    b.Delete();

    print_error("Delete(B)", b.err);
    CHECK(!b.err);
    CHECK(!doc.JRNL->err);

    /*
     * B is gone from the live DOM.
     */
    CHECK_EQ(doc.XPath<int>("count(/Root/B)"), 0);
    CHECK(b.node == nullptr);
    CHECK(b.doc == nullptr);

    /*
     * Re-fetch surviving nodes because their DOM attributes were modified.
     */
    root = doc.XPath<std::vector<XmlNode>>("/Root")[0];
    a = doc.XPath<std::vector<XmlNode>>("/Root/A")[0];
    c = doc.XPath<std::vector<XmlNode>>("/Root/C")[0];

    const std::string root_jid = root.XPath<std::string>("@JID");
    const std::string a_jid = a.XPath<std::string>("@JID");
    const std::string c_jid = c.XPath<std::string>("@JID");

    CHECK(!root_jid.empty());
    CHECK(!a_jid.empty());
    CHECK(!c_jid.empty());

    CHECK_EQ(root_jid.size(), std::size_t{16});
    CHECK_EQ(a_jid.size(), std::size_t{16});
    CHECK_EQ(c_jid.size(), std::size_t{16});

    /*
     * The deletion transaction itself preserves B's JID.
     */
    auto change_nodes = doc.JRNL->active_release.XPath<std::vector<XmlNode>>("./Change[last()]");
    XmlNode change = change_nodes.empty() ? XmlNode() : change_nodes[0];

    CHECK_EQ(change.XPath<std::string>("@Type"), std::string("Deletion"));
    std::string xml = change.XML();
    printf("Deletion transaction XML:\n%s\n", xml.c_str());

    const std::string b_jid = change.XPath<std::string>("@JID");

    CHECK(!b_jid.empty());
    CHECK_EQ(b_jid.size(), std::size_t{16});

    /*
     * Parent and immediate sibling identities describe B's original slot.
     */
    CHECK_EQ(change.XPath<std::string>("./Parent/@JID"), root_jid);
    CHECK_EQ(change.XPath<std::string>("./Before/@JID"), a_jid);
    CHECK_EQ(change.XPath<std::string>("./After/@JID"), c_jid);

    /*
     * All four JIDs must remain reserved by the journal.
     */
    CHECK(doc.JRNL->jid_map.find(root_jid) != doc.JRNL->jid_map.end());
    CHECK(doc.JRNL->jid_map.find(a_jid) != doc.JRNL->jid_map.end());
    CHECK(doc.JRNL->jid_map.find(b_jid) != doc.JRNL->jid_map.end());
    CHECK(doc.JRNL->jid_map.find(c_jid) != doc.JRNL->jid_map.end());

    CHECK(doc.JRNL->jid_map[root_jid] == root.node);
    CHECK(doc.JRNL->jid_map[a_jid] == a.node);
    CHECK(doc.JRNL->jid_map[c_jid] == c.node);

    /*
     * Deleted identity remains reserved but has no live source node.
     */
    CHECK(doc.JRNL->jid_map[b_jid] == nullptr);

    /*
     * Saved XML must contain the deleted logical node, including its JID.
     */
    const std::string encoded = change.XPath<std::string>("./Node");
    CHECK(!encoded.empty());

    const std::string deleted_xml = base64_decode(encoded);

    CHECK(deleted_xml.find("<B") != std::string::npos);
    CHECK(deleted_xml.find("delete me") != std::string::npos);
    CHECK(deleted_xml.find("JID=\"" + b_jid + "\"") != std::string::npos);

    /*
     * New deletion transaction begins unreversed.
     */
    CHECK(!change.XPath<bool>("./Reversed"));

    print_xml("source after journaled Delete(B)", doc);
    print_xml("journal after journaled Delete(B)", doc.JRNL);

    std::remove(path);
}

void test_journal_undo_delete_middle()
{
    banner("ActionDelete::Undo middle child");

    const char* path = "/tmp/xmlcls_test_undo_delete_middle.jrnl.xml";

    XmlDoc doc(std::string("<Root><A/><B>deleted</B><C/></Root>"));
    CHECK(!doc.err);

    doc.CreateJournal(path);
    CHECK(doc.JRNL != nullptr);
    CHECK(!doc.JRNL->err);

    XmlNode b = doc.XPath<std::vector<XmlNode>>("/Root/B")[0];
    b.Delete();

    CHECK(!b.err);
    CHECK(!doc.JRNL->err);
    CHECK_EQ(doc.XPath<int>("count(/Root/B)"), 0);

    auto change_nodes = doc.JRNL->active_release.XPath<std::vector<XmlNode>>("./Change[last()]");
    XmlNode change = change_nodes.empty() ? XmlNode() : change_nodes[0];

    CHECK_EQ(change.XPath<std::string>("@Type"), std::string("Deletion"));

    const std::string jid = change.XPath<std::string>("@JID");
    CHECK(!jid.empty());
    CHECK(doc.JRNL->jid_map[jid] == nullptr);

    doc.JRNL->Undo(change);

    print_error("Undo(Delete B)", doc.JRNL->err);
    CHECK(!doc.JRNL->err);

    CHECK_EQ(doc.XPath<std::string>("name(/Root/*[1])"), std::string("A"));
    CHECK_EQ(doc.XPath<std::string>("name(/Root/*[2])"), std::string("B"));
    CHECK_EQ(doc.XPath<std::string>("name(/Root/*[3])"), std::string("C"));
    CHECK_EQ(doc.XPath<std::string>("/Root/B"), std::string("deleted"));

    XmlNode restored = doc.XPath<std::vector<XmlNode>>("/Root/B")[0];

    CHECK_EQ(restored.XPath<std::string>("@JID"), jid);
    CHECK(doc.JRNL->jid_map[jid] == restored.node);

    CHECK(change.XPath<bool>("./Reversed"));

    const std::string ts = change.XPath<std::string>("./Reversed/@TimeStamp");
    CHECK(!ts.empty());
    CHECK(ts.find('T') != std::string::npos);
    CHECK(ts.back() == 'Z');

    std::remove(path);
}

void test_journal_undo_delete_first()
{
    banner("ActionDelete::Undo first child");

    const char* path = "/tmp/xmlcls_test_undo_delete_first.jrnl.xml";

    XmlDoc doc(std::string("<Root><A/><B/><C/></Root>"));
    doc.CreateJournal(path);

    XmlNode a = doc.XPath<std::vector<XmlNode>>("/Root/A")[0];
    a.Delete();

    CHECK(!a.err);
    CHECK(!doc.JRNL->err);

    auto change_nodes = doc.JRNL->active_release.XPath<std::vector<XmlNode>>("./Change[last()]");
    XmlNode change = change_nodes.empty() ? XmlNode() : change_nodes[0];

    CHECK(!change.XPath<bool>("./Before"));
    CHECK(change.XPath<bool>("./After"));

    doc.JRNL->Undo(change);
    CHECK(!doc.JRNL->err);

    CHECK_EQ(doc.XPath<std::string>("name(/Root/*[1])"), std::string("A"));
    CHECK_EQ(doc.XPath<std::string>("name(/Root/*[2])"), std::string("B"));
    CHECK_EQ(doc.XPath<std::string>("name(/Root/*[3])"), std::string("C"));

    std::remove(path);
}

void test_journal_undo_delete_last()
{
    banner("ActionDelete::Undo last child");

    const char* path = "/tmp/xmlcls_test_undo_delete_last.jrnl.xml";

    XmlDoc doc(std::string("<Root><A/><B/><C/></Root>"));
    doc.CreateJournal(path);

    XmlNode c = doc.XPath<std::vector<XmlNode>>("/Root/C")[0];
    c.Delete();

    CHECK(!c.err);
    CHECK(!doc.JRNL->err);

    auto change_nodes = doc.JRNL->active_release.XPath<std::vector<XmlNode>>("./Change[last()]");
    XmlNode change = change_nodes.empty() ? XmlNode() : change_nodes[0];

    CHECK(change.XPath<bool>("./Before"));
    CHECK(!change.XPath<bool>("./After"));

    doc.JRNL->Undo(change);
    CHECK(!doc.JRNL->err);

    CHECK_EQ(doc.XPath<std::string>("name(/Root/*[1])"), std::string("A"));
    CHECK_EQ(doc.XPath<std::string>("name(/Root/*[2])"), std::string("B"));
    CHECK_EQ(doc.XPath<std::string>("name(/Root/*[3])"), std::string("C"));

    std::remove(path);
}

void test_journal_undo_delete_only_child()
{
    banner("ActionDelete::Undo only child");

    const char* path = "/tmp/xmlcls_test_undo_delete_only.jrnl.xml";

    XmlDoc doc(std::string("<Root><A>only</A></Root>"));
    doc.CreateJournal(path);

    XmlNode a = doc.XPath<std::vector<XmlNode>>("/Root/A")[0];
    a.Delete();

    CHECK(!a.err);
    CHECK(!doc.JRNL->err);

    auto change_nodes = doc.JRNL->active_release.XPath<std::vector<XmlNode>>("./Change[last()]");
    XmlNode change = change_nodes.empty() ? XmlNode() : change_nodes[0];

    CHECK(!change.XPath<bool>("./Before"));
    CHECK(!change.XPath<bool>("./After"));
    CHECK_EQ(doc.XPath<int>("count(/Root/*)"), 0);

    doc.JRNL->Undo(change);
    CHECK(!doc.JRNL->err);

    CHECK_EQ(doc.XPath<int>("count(/Root/*)"), 1);
    CHECK_EQ(doc.XPath<std::string>("name(/Root/*[1])"), std::string("A"));
    CHECK_EQ(doc.XPath<std::string>("/Root/A"), std::string("only"));

    std::remove(path);
}

void test_journal_undo_delete_parent_conflict()
{
    banner("ActionDelete::Undo parent conflict");

    const char* path = "/tmp/xmlcls_test_undo_delete_parent_conflict.jrnl.xml";

    XmlDoc doc(std::string("<Outer><Parent><A/><B/><C/></Parent></Outer>"));
    CHECK(!doc.err);

    doc.CreateJournal(path);
    CHECK(doc.JRNL != nullptr);
    CHECK(!doc.JRNL->err);

    /*
     * First transaction: delete B.
     */
    XmlNode b = doc.XPath<std::vector<XmlNode>>("/Outer/Parent/B")[0];
    b.Delete();

    CHECK(!b.err);
    CHECK(!doc.JRNL->err);
    CHECK_EQ(doc.XPath<int>("count(/Outer/Parent/B)"), 0);

    auto b_change_nodes = doc.JRNL->active_release.XPath<std::vector<XmlNode>>("./Change[last()]");
    XmlNode b_change = b_change_nodes.empty() ? XmlNode() : b_change_nodes[0];

    CHECK_EQ(b_change.XPath<std::string>("@Type"), std::string("Deletion"));

    const std::string parent_jid = b_change.XPath<std::string>("./Parent/@JID");
    CHECK(!parent_jid.empty());
    CHECK(doc.JRNL->jid_map[parent_jid] != nullptr);

    /*
     * Second transaction: delete B's parent.
     *
     * This makes the earlier B deletion impossible to undo without first
     * restoring Parent.
     */
    XmlNode parent = doc.XPath<std::vector<XmlNode>>("/Outer/Parent")[0];
    parent.Delete();

    CHECK(!parent.err);
    CHECK(!doc.JRNL->err);
    CHECK_EQ(doc.XPath<int>("count(/Outer/Parent)"), 0);

    XmlNode parent_change = doc.JRNL->active_release.XPath<std::vector<XmlNode>>("./Change[last()]")[0];

    CHECK_EQ(parent_change.XPath<std::string>("@Type"), std::string("Deletion"));
    CHECK_EQ(parent_change.XPath<std::string>("@JID"), parent_jid);
    CHECK(doc.JRNL->jid_map[parent_jid] == nullptr);

    /*
     * Attempt to undo the older B deletion while its required Parent
     * remains deleted.
     */
    doc.JRNL->Undo(b_change);

    CHECK(doc.JRNL->err);

    if (doc.JRNL->err) {
        CHECK(doc.JRNL->err.level == lvl::INFO);
        CHECK(doc.JRNL->err.msg.find("Conflict") != std::string::npos);
    }

    /*
     * Nothing should have been restored.
     */
    CHECK_EQ(doc.XPath<int>("count(/Outer/Parent)"), 0);

    /*
     * Failed/conflicted undo must not mark the original action reversed.
     */
    CHECK(!b_change.XPath<bool>("./Reversed"));

    std::remove(path);
}

void test_journal_undo_add()
{
    banner("ActionAdd::Undo");

    const char* path = "/tmp/xmlcls_test_undo_add.jrnl.xml";

    XmlDoc doc(std::string("<Root><A/></Root>"));
    doc.CreateJournal(path);

    XmlNode root = doc.XPath<std::vector<XmlNode>>("/Root")[0];
    XmlNode b = root.AddChild("<B>added</B>");

    CHECK(!b.err);
    CHECK(!doc.JRNL->err);

    const std::string jid = b.XPath<std::string>("@JID");

    auto NL = doc.JRNL->active_release.XPath<std::vector<XmlNode>>("./Change[last()]");
    XmlNode change = NL.size() > 0 ? NL[0] : XmlNode();

    CHECK_EQ(change.XPath<std::string>("@Type"), std::string("Add"));
    CHECK_EQ(change.XPath<std::string>("@JID"), jid);
    CHECK(doc.JRNL->jid_map[jid] == b.node);

    doc.JRNL->Undo(change);

    CHECK(!doc.JRNL->err);
    CHECK_EQ(doc.XPath<int>("count(/Root/B)"), 0);
    CHECK(doc.JRNL->jid_map[jid] == nullptr);
    CHECK(change.XPath<bool>("./Reversed"));

    std::remove(path);
}

void test_journal_stamp_state()
{
    banner("XmlJrnl::StampState");

    const char* path = "/tmp/xmlcls_test_state.jrnl.xml";

    XmlDoc doc(std::string("<Root><A/></Root>"));
    CHECK(!doc.err);

    doc.CreateJournal(path);
    CHECK(doc.JRNL != nullptr);
    CHECK(!doc.JRNL->err);

    const std::string state_jid =
        doc.JRNL->StampState("Save", "Test checkpoint");

    CHECK(!doc.JRNL->err);
    CHECK(!state_jid.empty());
    CHECK_EQ(state_jid.size(), std::size_t{16});

    /*
     * Source DOM must identify the State it corresponds to.
     */
    CHECK_EQ(doc.XPath<std::string>("/Root/@STATE_JID"), state_jid);
    CHECK_EQ(doc.XPath<std::string>("/Root/@JRNL"), std::string(path));

    /*
     * Journal State must carry the same identity and metadata.
     */
    XmlNode state =
        doc.JRNL->active_release.XPath<std::vector<XmlNode>>("./State[last()]")[0];

    CHECK_EQ(state.XPath<std::string>("@JID"), state_jid);
    CHECK_EQ(state.XPath<std::string>("@Type"), std::string("Save"));
    CHECK_EQ(state.XPath<std::string>("@Note"), std::string("Test checkpoint"));

    const std::string ts = state.XPath<std::string>("@TimeStamp");
    CHECK(!ts.empty());
    CHECK(ts.find('T') != std::string::npos);
    CHECK(ts.back() == 'Z');

    /*
     * State JIDs share the journal namespace, but do not identify
     * a live source xmlNodePtr.
     */
    auto it = doc.JRNL->jid_map.find(state_jid);

    CHECK(it != doc.JRNL->jid_map.end());

    if (it != doc.JRNL->jid_map.end())
        CHECK(it->second == nullptr);

    std::remove(path);
}

void test_journal_build_jid_map_with_state()
{
    banner("XmlJrnl::BuildJIDMap with State");

    XmlDoc doc(std::string(
        "<Root JID=\"1111111111111111\" STATE_JID=\"3333333333333333\">"
        "  <A JID=\"2222222222222222\"/>"
        "</Root>"
    ));

    const std::string journal_xml =
        "<JRNL>"
        "  <Release Number=\"0\" Open=\"2026-01-01T00:00:00Z\" Close=\"\">"
        "    <Release Number=\"1\" Open=\"2026-01-01T00:00:00Z\" Close=\"\">"
        "      <Change Type=\"Deletion\" JID=\"4444444444444444\" TimeStamp=\"2026-01-01T00:00:01Z\">"
        "      </Change>"
        "      <State Type=\"Save\" JID=\"3333333333333333\" TimeStamp=\"2026-01-01T00:00:02Z\"/>"
        "    </Release>"
        "  </Release>"
        "</JRNL>";

    XmlJrnl journal(doc, journal_xml);

    CHECK(!journal.err);

    CHECK(journal.jid_map.find("1111111111111111") != journal.jid_map.end());
    CHECK(journal.jid_map.find("2222222222222222") != journal.jid_map.end());
    CHECK(journal.jid_map.find("3333333333333333") != journal.jid_map.end());
    CHECK(journal.jid_map.find("4444444444444444") != journal.jid_map.end());

    CHECK(journal.jid_map["1111111111111111"] != nullptr);
    CHECK(journal.jid_map["2222222222222222"] != nullptr);
    CHECK(journal.jid_map["3333333333333333"] == nullptr);
    CHECK(journal.jid_map["4444444444444444"] == nullptr);
}

void test_journal_state_validation()
{
    banner("Journal STATE_JID validation");

    const char* dom_path = "/tmp/xmlcls_state_validation.xml";
    const char* jrnl_path = "/tmp/xmlcls_state_validation.jrnl.xml";

    std::remove(dom_path);
    std::remove(jrnl_path);

    std::string state_jid;

    /*
     * ------------------------------------------------------------
     * Create and save a valid DOM/JRNL pair.
     * Save() should StampState("Save"), write STATE_JID into the
     * source document element, save the source DOM, then save the journal.
     * ------------------------------------------------------------
     */
    {
        XmlDoc doc(std::string("<Root><A>original</A></Root>"));
        CHECK(!doc.err);

        doc.CreateJournal(jrnl_path);
        CHECK(doc.JRNL != nullptr);
        CHECK(!doc.JRNL->err);

        doc.Save(dom_path);

        print_error("Save valid DOM/JRNL", doc.err);
        CHECK(!doc.err);
        CHECK(!doc.immutable);

        state_jid = doc.XPath<std::string>("/*/@STATE_JID");

        CHECK(!state_jid.empty());
        CHECK_EQ(state_jid.size(), std::size_t{16});

        XmlNode state = doc.JRNL->XPath<XmlNode>("(//State)[last()]");
        CHECK(!doc.JRNL->err);

        CHECK_EQ(state.XPath<std::string>("@JID"), state_jid);
        CHECK_EQ(state.XPath<std::string>("@Type"), std::string("Save"));
    }

    /*
     * ------------------------------------------------------------
     * Reopen the saved pair.
     *
     * STATE_JID in the source must match the journal's latest State,
     * so the source remains mutable.
     * ------------------------------------------------------------
     */
    {
        XmlDoc doc(dom_path);

        print_error("Open valid DOM/JRNL", doc.err);

        CHECK(doc.JRNL != nullptr);
        CHECK(!doc.err);
        CHECK(!doc.JRNL->err);
        CHECK(!doc.immutable);

        CHECK_EQ(doc.XPath<std::string>("/*/@STATE_JID"), state_jid);
        CHECK_EQ(doc.XPath<std::string>("/*/@JRNL"), std::string(jrnl_path));
        CHECK_EQ(doc.JRNL->XPath<std::string>("(//State)[last()]/@JID"), state_jid);

        /* Compatibility: an older caller may still open explicitly. */
        XmlJrnl* opened_automatically = doc.JRNL;
        doc.OpenJournal(jrnl_path);
        CHECK(doc.JRNL == opened_automatically);
        CHECK(!doc.err);
    }

    /*
     * Reopen the saved DOM through the public XmlCls interface.
     * Document construction, journal attachment, and cleanup
     * are entirely the responsibility of XmlDoc.
     */
    {
        XmlDoc attached(dom_path);

        CHECK(attached.JRNL != nullptr);
        CHECK(!attached.err);
        CHECK(!attached.immutable);

        CHECK_EQ(attached.XPath<std::string>("/*/@STATE_JID"), state_jid);
    }

    /*
     * ------------------------------------------------------------
     * Corrupt the journal independently.
     *
     * Open it as an ordinary XmlDoc -- no journal attached -- and remove
     * the State referenced by the source DOM.
     * ------------------------------------------------------------
     */
    {
        XmlDoc journal(jrnl_path);
        CHECK(!journal.err);

        auto states = journal.XPath<std::vector<XmlNode>>("//State");
        CHECK(!states.empty());

        XmlNode last_state = states.back();

        CHECK_EQ(last_state.XPath<std::string>("@JID"), state_jid);

        last_state.Delete();
        CHECK(!last_state.err);

        journal.Save();

        print_error("Save corrupted journal", journal.err);
        CHECK(!journal.err);

        CHECK_EQ(journal.XPath<int>("count(//State[@JID='" + state_jid + "'])"), 0);
    }

    /*
     * ------------------------------------------------------------
     * Reopen the unchanged source against the damaged journal.
     *
     * The source explicitly claims STATE_JID=state_jid, but the journal
     * can no longer substantiate that State.  This is an expected
     * production/control condition, so report WARN and inhibit mutation.
     * ------------------------------------------------------------
     */
    {
        XmlDoc doc(dom_path);

        CHECK(doc.immutable);
        CHECK(doc.err);

        if (doc.err) {
            CHECK(doc.err.level == lvl::WARN);
            CHECK(doc.err.msg.find("State") != std::string::npos ||
                  doc.err.msg.find("STATE_JID") != std::string::npos);
        }

        /*
         * The DOM must still be readable.
         */
        CHECK_EQ(doc.XPath<std::string>("/Root/A"), std::string("original"));

        /*
         * But normal XmlCls mutation must be inhibited.
         */
        XmlNode a = doc.XPath<std::vector<XmlNode>>("/Root/A")[0];
        a.parse("<A>should not happen</A>");

        CHECK(a.err);

        if (a.err)
            CHECK(a.err.level == lvl::WARN);

        CHECK_EQ(doc.XPath<std::string>("/Root/A"), std::string("original"));
    }

    std::remove(dom_path);
    std::remove(jrnl_path);
}

void test_relative_journal_filename()
{
    banner("Relative journal filename metadata");

    const char* dom_path = "/tmp/xmlcls_relative_journal.xml";
    const char* jrnl_name = "xmlcls_relative_journal.xml.jrnl";
    const char* jrnl_path = "/tmp/xmlcls_relative_journal.xml.jrnl";

    {
        XmlDoc doc(std::string("<Root><A/></Root>"));
        CHECK(!doc.err);

        doc.Save(dom_path);
        CHECK(!doc.err);

        doc.CreateJournal(jrnl_name);
        CHECK(doc.JRNL != nullptr);
        CHECK(!doc.JRNL->err);
        CHECK_EQ(doc.XPath<std::string>("/*/@JRNL"), std::string(jrnl_name));

        doc.Save();
        CHECK(!doc.err);
    }

    {
        XmlDoc doc(dom_path);
        CHECK(!doc.err);
        CHECK_EQ(doc.XPath<std::string>("/*/@JRNL"), std::string(jrnl_name));
        CHECK(doc.JRNL != nullptr);
        CHECK(!doc.err);
        CHECK(!doc.immutable);
    }

    std::remove(dom_path);
    std::remove(jrnl_path);
}

void test_journal_move_before()
{
    banner("ActionMove::MoveBefore / Undo");

    const char* path = "/tmp/xmlcls_test_move_before.jrnl.xml";

    XmlDoc doc(std::string("<Root><A/><B/><C/><D/></Root>"));
    CHECK(!doc.err);

    doc.CreateJournal(path);
    CHECK(doc.JRNL != nullptr);
    CHECK(!doc.JRNL->err);

    XmlNode b = doc.XPath<std::vector<XmlNode>>("/Root/B")[0];
    XmlNode d = doc.XPath<std::vector<XmlNode>>("/Root/D")[0];

    /*
     * Initial element order:
     *     A B C D
     */
    CHECK_EQ(doc.XPath<std::string>("name(/Root/*[1])"), std::string("A"));
    CHECK_EQ(doc.XPath<std::string>("name(/Root/*[2])"), std::string("B"));
    CHECK_EQ(doc.XPath<std::string>("name(/Root/*[3])"), std::string("C"));
    CHECK_EQ(doc.XPath<std::string>("name(/Root/*[4])"), std::string("D"));

    d.Move<Before>(b);

    print_error("MoveBefore(D, B)", d.err);
    CHECK(!d.err);
    CHECK(!doc.JRNL->err);

    /*
     * New order:
     *     A D B C
     */
    CHECK_EQ(doc.XPath<std::string>("name(/Root/*[1])"), std::string("A"));
    CHECK_EQ(doc.XPath<std::string>("name(/Root/*[2])"), std::string("D"));
    CHECK_EQ(doc.XPath<std::string>("name(/Root/*[3])"), std::string("B"));
    CHECK_EQ(doc.XPath<std::string>("name(/Root/*[4])"), std::string("C"));

    XmlNode change = doc.JRNL->active_release.XPath<std::vector<XmlNode>>("./Change[last()]")[0];

    CHECK_EQ(change.XPath<std::string>("@Type"), std::string("Move"));

    const std::string d_jid = d.XPath<std::string>("@JID");
    CHECK(!d_jid.empty());
    CHECK_EQ(change.XPath<std::string>("@JID"), d_jid);

    /*
     * Original slot:
     *     C < D < end
     */
    CHECK_EQ(change.XPath<std::string>("./From/Before/@JID"),
             doc.XPath<std::string>("/Root/C/@JID"));

    CHECK(!change.XPath<bool>("./From/After"));

    /*
     * Destination slot:
     *     A < D < B
     */
    CHECK_EQ(change.XPath<std::string>("./To/Before/@JID"),
             doc.XPath<std::string>("/Root/A/@JID"));

    CHECK_EQ(change.XPath<std::string>("./To/After/@JID"),
             doc.XPath<std::string>("/Root/B/@JID"));

    CHECK(!change.XPath<bool>("./Reversed"));

    /*
     * Undo must restore the exact original sibling order.
     */
    doc.JRNL->Undo(change);

    print_error("Undo(Move)", doc.JRNL->err);
    CHECK(!doc.JRNL->err);

    CHECK_EQ(doc.XPath<std::string>("name(/Root/*[1])"), std::string("A"));
    CHECK_EQ(doc.XPath<std::string>("name(/Root/*[2])"), std::string("B"));
    CHECK_EQ(doc.XPath<std::string>("name(/Root/*[3])"), std::string("C"));
    CHECK_EQ(doc.XPath<std::string>("name(/Root/*[4])"), std::string("D"));

    /*
     * Move does not replace the physical node or its logical identity.
     */
    XmlNode restored_d = doc.XPath<std::vector<XmlNode>>("/Root/D")[0];

    CHECK_EQ(restored_d.XPath<std::string>("@JID"), d_jid);
    CHECK(doc.JRNL->jid_map[d_jid] == restored_d.node);
    CHECK(restored_d.node == d.node);

    CHECK(change.XPath<bool>("./Reversed"));

    const std::string ts = change.XPath<std::string>("./Reversed/@TimeStamp");
    CHECK(!ts.empty());
    CHECK(ts.find('T') != std::string::npos);
    CHECK(ts.back() == 'Z');

    std::remove(path);
}

void test_named_move_methods_without_journal()
{
    banner("Named XmlNode move methods without journal");

    XmlDoc doc(std::string("<Root><A/><B/><Group><C/></Group></Root>"));
    CHECK(!doc.err);

    XmlNode a = doc.XPath<XmlNode>("/Root/A");
    XmlNode b = doc.XPath<XmlNode>("/Root/B");
    XmlNode group = doc.XPath<XmlNode>("/Root/Group");

    a.MoveAfter(b);
    CHECK(!a.err);
    CHECK_EQ(doc.XPath<std::string>("name(/Root/*[1])"), std::string("B"));
    CHECK_EQ(doc.XPath<std::string>("name(/Root/*[2])"), std::string("A"));

    a.MoveBefore(b);
    CHECK(!a.err);
    CHECK_EQ(doc.XPath<std::string>("name(/Root/*[1])"), std::string("A"));
    CHECK_EQ(doc.XPath<std::string>("name(/Root/*[2])"), std::string("B"));

    a.MoveChild(group);
    CHECK(!a.err);
    CHECK_EQ(doc.XPath<int>("count(/Root/Group/*)"), 2);
    CHECK_EQ(doc.XPath<std::string>("name(/Root/Group/*[2])"), std::string("A"));
}

void test_journal_move_after()
{
    banner("ActionMove::MoveAfter / Undo");

    const char* path = "/tmp/xmlcls_test_move_after.jrnl.xml";

    XmlDoc doc(std::string("<Root><A/><B/><C/><D/></Root>"));
    CHECK(!doc.err);

    doc.CreateJournal(path);
    CHECK(doc.JRNL != nullptr);
    CHECK(!doc.JRNL->err);

    XmlNode a = doc.XPath<std::vector<XmlNode>>("/Root/A")[0];
    XmlNode c = doc.XPath<std::vector<XmlNode>>("/Root/C")[0];

    /*
     * A B C D
     * Move A after C -> B C A D
     */
    a.Move<After>(c);

    CHECK(!a.err);
    CHECK(!doc.JRNL->err);

    CHECK_EQ(doc.XPath<std::string>("name(/Root/*[1])"), std::string("B"));
    CHECK_EQ(doc.XPath<std::string>("name(/Root/*[2])"), std::string("C"));
    CHECK_EQ(doc.XPath<std::string>("name(/Root/*[3])"), std::string("A"));
    CHECK_EQ(doc.XPath<std::string>("name(/Root/*[4])"), std::string("D"));

    XmlNode change = doc.JRNL->active_release.XPath<std::vector<XmlNode>>("./Change[last()]")[0];

    CHECK_EQ(change.XPath<std::string>("@Type"), std::string("Move"));

    const std::string a_jid = a.XPath<std::string>("@JID");
    CHECK_EQ(change.XPath<std::string>("@JID"), a_jid);

    /*
     * Original slot: start < A < B
     */
    CHECK(!change.XPath<bool>("./From/Before"));
    CHECK_EQ(change.XPath<std::string>("./From/After/@JID"), doc.XPath<std::string>("/Root/B/@JID"));

    /*
     * Destination slot: C < A < D
     */
    CHECK_EQ(change.XPath<std::string>("./To/Before/@JID"), doc.XPath<std::string>("/Root/C/@JID"));
    CHECK_EQ(change.XPath<std::string>("./To/After/@JID"), doc.XPath<std::string>("/Root/D/@JID"));

    doc.JRNL->Undo(change);

    CHECK(!doc.JRNL->err);

    CHECK_EQ(doc.XPath<std::string>("name(/Root/*[1])"), std::string("A"));
    CHECK_EQ(doc.XPath<std::string>("name(/Root/*[2])"), std::string("B"));
    CHECK_EQ(doc.XPath<std::string>("name(/Root/*[3])"), std::string("C"));
    CHECK_EQ(doc.XPath<std::string>("name(/Root/*[4])"), std::string("D"));

    XmlNode restored_a = doc.XPath<std::vector<XmlNode>>("/Root/A")[0];

    CHECK_EQ(restored_a.XPath<std::string>("@JID"), a_jid);
    CHECK(restored_a.node == a.node);
    CHECK(doc.JRNL->jid_map[a_jid] == restored_a.node);
    CHECK(change.XPath<bool>("./Reversed"));

    std::remove(path);
}

void test_journal_move_child()
{
    banner("ActionMove::MoveChild / Undo");

    const char* path = "/tmp/xmlcls_test_move_child.jrnl.xml";

    XmlDoc doc(std::string(
        "<Root>"
        "  <Left><A/><B/></Left>"
        "  <Right><C/><D/></Right>"
        "</Root>"
    ));

    CHECK(!doc.err);

    doc.CreateJournal(path);
    CHECK(doc.JRNL != nullptr);
    CHECK(!doc.JRNL->err);

    XmlNode b = doc.XPath<std::vector<XmlNode>>("/Root/Left/B")[0];
    XmlNode right = doc.XPath<std::vector<XmlNode>>("/Root/Right")[0];

    const std::string b_jid_before = b.JID();
    CHECK(!b.err);

    /*
     * Left:  A B
     * Right: C D
     *
     * Move B as final child of Right:
     *
     * Left:  A
     * Right: C D B
     */
    b.Move<Child>(right);

    CHECK(!b.err);
    CHECK(!doc.JRNL->err);

    CHECK_EQ(doc.XPath<int>("count(/Root/Left/*)"), 1);
    CHECK_EQ(doc.XPath<std::string>("name(/Root/Left/*[1])"), std::string("A"));

    CHECK_EQ(doc.XPath<int>("count(/Root/Right/*)"), 3);
    CHECK_EQ(doc.XPath<std::string>("name(/Root/Right/*[1])"), std::string("C"));
    CHECK_EQ(doc.XPath<std::string>("name(/Root/Right/*[2])"), std::string("D"));
    CHECK_EQ(doc.XPath<std::string>("name(/Root/Right/*[3])"), std::string("B"));

    XmlNode change = doc.JRNL->active_release.XPath<std::vector<XmlNode>>("./Change[last()]")[0];

    CHECK_EQ(change.XPath<std::string>("@Type"), std::string("Move"));
    CHECK_EQ(change.XPath<std::string>("@JID"), b_jid_before);

    CHECK_EQ(change.XPath<std::string>("./From/Parent/@JID"), doc.XPath<std::string>("/Root/Left/@JID"));
    CHECK_EQ(change.XPath<std::string>("./To/Parent/@JID"), doc.XPath<std::string>("/Root/Right/@JID"));

    CHECK_EQ(change.XPath<std::string>("./From/Before/@JID"), doc.XPath<std::string>("/Root/Left/A/@JID"));
    CHECK(!change.XPath<bool>("./From/After"));

    CHECK_EQ(change.XPath<std::string>("./To/Before/@JID"), doc.XPath<std::string>("/Root/Right/D/@JID"));
    CHECK(!change.XPath<bool>("./To/After"));

    doc.JRNL->Undo(change);

    CHECK(!doc.JRNL->err);

    CHECK_EQ(doc.XPath<int>("count(/Root/Left/*)"), 2);
    CHECK_EQ(doc.XPath<std::string>("name(/Root/Left/*[1])"), std::string("A"));
    CHECK_EQ(doc.XPath<std::string>("name(/Root/Left/*[2])"), std::string("B"));

    CHECK_EQ(doc.XPath<int>("count(/Root/Right/*)"), 2);
    CHECK_EQ(doc.XPath<std::string>("name(/Root/Right/*[1])"), std::string("C"));
    CHECK_EQ(doc.XPath<std::string>("name(/Root/Right/*[2])"), std::string("D"));

    XmlNode restored_b = doc.XPath<std::vector<XmlNode>>("/Root/Left/B")[0];

    CHECK_EQ(restored_b.XPath<std::string>("@JID"), b_jid_before);
    CHECK(restored_b.node == b.node);
    CHECK(doc.JRNL->jid_map[b_jid_before] == restored_b.node);

    std::remove(path);
}

void test_move_noop()
{
    banner("Move position no-op");

    const char* path = "/tmp/xmlcls_test_move_noop.jrnl.xml";

    XmlDoc doc(std::string("<Root><A/><B/><C/></Root>"));
    doc.CreateJournal(path);

    XmlNode b = doc.XPath<std::vector<XmlNode>>("/Root/B")[0];
    XmlNode c = doc.XPath<std::vector<XmlNode>>("/Root/C")[0];
    XmlNode root = doc.XPath<std::vector<XmlNode>>("/Root")[0];

    const int changes = doc.JRNL->active_release.XPath<int>("count(./Change)");

    /*
     * B is already immediately before C.
     */
    b.Move<Before>(c);

    CHECK(!b.err);
    CHECK_EQ(doc.JRNL->active_release.XPath<int>("count(./Change)"), changes);

    /*
     * C is already the final child of Root.
     */
    c.Move<Child>(root);

    CHECK(!c.err);
    CHECK_EQ(doc.JRNL->active_release.XPath<int>("count(./Change)"), changes);

    CHECK_EQ(doc.XPath<std::string>("name(/Root/*[1])"), std::string("A"));
    CHECK_EQ(doc.XPath<std::string>("name(/Root/*[2])"), std::string("B"));
    CHECK_EQ(doc.XPath<std::string>("name(/Root/*[3])"), std::string("C"));

    std::remove(path);
}

void test_xmldoc_xpath_xmlnode()
{
    banner("XmlDoc::XPath<XmlNode>");

    XmlDoc doc(std::string(
        "<Root>"
        "  <A>one</A>"
        "  <A>two</A>"
        "  <B>three</B>"
        "</Root>"
    ));

    CHECK(!doc.err);

    /*
     * Exactly one node.
     */
    XmlNode b = doc.XPath<XmlNode>("/Root/B");

    CHECK(!doc.err);
    CHECK(b.node != nullptr);
    CHECK_EQ(b.XPath<std::string>("."), std::string("three"));

    /*
     * No nodes.
     */
    doc.err = {};

    XmlNode none = doc.XPath<XmlNode>("/Root/C");

    CHECK(doc.err);
    CHECK(none.node == nullptr);

    if (doc.err)
        CHECK(doc.err.level == lvl::ERR);

    /*
     * Multiple nodes: return the first, but report ambiguity.
     */
    doc.err = {};

    XmlNode first = doc.XPath<XmlNode>("/Root/A");

    CHECK(doc.err);
    CHECK(first.node != nullptr);
    CHECK_EQ(first.XPath<std::string>("."), std::string("one"));

    if (doc.err)
        CHECK(doc.err.level == lvl::WARN);

    /*
     * Wrong result type.
     */
    doc.err = {};

    XmlNode wrong = doc.XPath<XmlNode>("count(/Root/A)");

    CHECK(doc.err);
    CHECK(wrong.node == nullptr);

    if (doc.err)
        CHECK(doc.err.level == lvl::ERR);
}

void test_xmlnode_xpath_xmlnode()
{
    banner("XmlNode::XPath<XmlNode>");

    XmlDoc doc(std::string(
        "<Root>"
        "  <Group>"
        "    <A>one</A>"
        "    <A>two</A>"
        "    <B>three</B>"
        "  </Group>"
        "</Root>"
    ));

    CHECK(!doc.err);

    XmlNode group = doc.XPath<XmlNode>("/Root/Group");

    CHECK(!doc.err);
    CHECK(group.node != nullptr);

    /*
     * Exactly one relative node.
     */
    XmlNode b = group.XPath<XmlNode>("./B");

    CHECK(!group.err);
    CHECK(b.node != nullptr);
    CHECK_EQ(b.XPath<std::string>("."), std::string("three"));

    /*
     * No relative nodes.
     */
    group.err = {};

    XmlNode none = group.XPath<XmlNode>("./C");

    CHECK(group.err);
    CHECK(none.node == nullptr);

    if (group.err)
        CHECK(group.err.level == lvl::ERR);

    /*
     * Multiple relative nodes: return first + WARN.
     */
    group.err = {};

    XmlNode first = group.XPath<XmlNode>("./A");

    CHECK(group.err);
    CHECK(first.node != nullptr);
    CHECK_EQ(first.XPath<std::string>("."), std::string("one"));

    if (group.err)
        CHECK(group.err.level == lvl::WARN);

    /*
     * Wrong result type.
     */
    group.err = {};

    XmlNode wrong = group.XPath<XmlNode>("count(./A)");

    CHECK(group.err);
    CHECK(wrong.node == nullptr);

    if (group.err)
        CHECK(group.err.level == lvl::ERR);
}

void test_journal_undo_move_conflict()
{
    banner("ActionMove::Undo conflict");

    const char* path = "/tmp/xmlcls_test_undo_move_conflict.jrnl.xml";

    XmlDoc doc(std::string("<Root><A/><B/><C/><D/></Root>"));
    CHECK(!doc.err);

    doc.CreateJournal(path);
    CHECK(doc.JRNL != nullptr);
    CHECK(!doc.JRNL->err);

    XmlNode b = doc.XPath<XmlNode>("/Root/B");
    XmlNode c = doc.XPath<XmlNode>("/Root/C");
    XmlNode d = doc.XPath<XmlNode>("/Root/D");

    /*
     * First transaction:
     *
     * A B C D
     *     ->
     * A D B C
     */
    d.Move<Before>(b);

    CHECK(!d.err);
    CHECK(!doc.JRNL->err);

    XmlNode move_change = doc.JRNL->active_release.XPath<XmlNode>("./Change[last()]");

    CHECK_EQ(move_change.XPath<std::string>("@Type"), std::string("Move"));

    /*
     * Disturb the destination slot with another transaction:
     *
     * A D B C
     *     ->
     * A B D C
     *
     * D is no longer in the To slot recorded by the first Move.
     */
    b.Move<Before>(d);

    CHECK(!b.err);
    CHECK(!doc.JRNL->err);

    CHECK_EQ(doc.XPath<std::string>("name(/Root/*[1])"), std::string("A"));
    CHECK_EQ(doc.XPath<std::string>("name(/Root/*[2])"), std::string("B"));
    CHECK_EQ(doc.XPath<std::string>("name(/Root/*[3])"), std::string("D"));
    CHECK_EQ(doc.XPath<std::string>("name(/Root/*[4])"), std::string("C"));

    /*
     * Undoing the first Move must now conflict rather than silently
     * rearranging the subsequently edited sequence.
     */
    doc.JRNL->Undo(move_change);

    CHECK(doc.JRNL->err);

    if (doc.JRNL->err) {
        CHECK(doc.JRNL->err.level == lvl::INFO);
        CHECK(doc.JRNL->err.msg.find("Conflict") != std::string::npos);
    }

    /*
     * Conflict must leave the DOM and original transaction untouched.
     */
    CHECK_EQ(doc.XPath<std::string>("name(/Root/*[1])"), std::string("A"));
    CHECK_EQ(doc.XPath<std::string>("name(/Root/*[2])"), std::string("B"));
    CHECK_EQ(doc.XPath<std::string>("name(/Root/*[3])"), std::string("D"));
    CHECK_EQ(doc.XPath<std::string>("name(/Root/*[4])"), std::string("C"));

    CHECK(!move_change.XPath<bool>("./Reversed"));

    std::remove(path);
}

void test_journal_redo()
{
    banner("Journal Redo Modify/Delete/Add/Move");

    const char* path = "/tmp/xmlcls_test_redo.jrnl.xml";
    XmlDoc doc(std::string("<Root><A>old</A><B/></Root>"));
    CHECK(!doc.err);
    doc.CreateJournal(path);
    CHECK(doc.JRNL != nullptr);
    CHECK(!doc.JRNL->err);

    XmlNode a = doc.XPath<std::vector<XmlNode>>("/Root/A")[0];
    a.parse("<A>new</A>");
    CHECK(!a.err);
    doc.JRNL->Undo();
    CHECK(!doc.JRNL->err);
    CHECK_EQ(doc.XPath<std::string>("/Root/A"), std::string("old"));
    doc.JRNL->Redo();
    CHECK(!doc.JRNL->err);
    CHECK_EQ(doc.XPath<std::string>("/Root/A"), std::string("new"));

    XmlNode b = doc.XPath<std::vector<XmlNode>>("/Root/B")[0];
    b.Delete();
    CHECK(!b.err);
    doc.JRNL->Undo();
    CHECK(!doc.JRNL->err);
    CHECK_EQ(doc.XPath<int>("count(/Root/B)"), 1);
    doc.JRNL->Redo();
    CHECK(!doc.JRNL->err);
    CHECK_EQ(doc.XPath<int>("count(/Root/B)"), 0);

    XmlNode root = doc.XPath<std::vector<XmlNode>>("/Root")[0];
    XmlNode c = root.AddChild("<C/>");
    CHECK(!c.err);
    doc.JRNL->Undo();
    CHECK(!doc.JRNL->err);
    CHECK_EQ(doc.XPath<int>("count(/Root/C)"), 0);
    doc.JRNL->Redo();
    CHECK(!doc.JRNL->err);
    CHECK_EQ(doc.XPath<int>("count(/Root/C)"), 1);

    a = doc.XPath<std::vector<XmlNode>>("/Root/A")[0];
    c = doc.XPath<std::vector<XmlNode>>("/Root/C")[0];
    c.Move<Before>(a);
    CHECK(!c.err);
    CHECK_EQ(doc.XPath<std::string>("name(/Root/*[1])"), std::string("C"));
    doc.JRNL->Undo();
    CHECK(!doc.JRNL->err);
    CHECK_EQ(doc.XPath<std::string>("name(/Root/*[1])"), std::string("A"));
    doc.JRNL->Redo();
    CHECK(!doc.JRNL->err);
    CHECK_EQ(doc.XPath<std::string>("name(/Root/*[1])"), std::string("C"));

    /* A new mutation after Undo abandons the old redo branch. */
    XmlNode d = root.AddChild("<D/>");
    CHECK(!d.err);
    doc.JRNL->Undo();
    CHECK_EQ(doc.XPath<int>("count(/Root/D)"), 0);

    XmlNode e = root.AddChild("<E/>");
    CHECK(!e.err);
    doc.JRNL->Undo();
    CHECK_EQ(doc.XPath<int>("count(/Root/E)"), 0);
    doc.JRNL->Redo();
    CHECK(!doc.JRNL->err);
    CHECK_EQ(doc.XPath<int>("count(/Root/D)"), 0);
    CHECK_EQ(doc.XPath<int>("count(/Root/E)"), 1);

    doc.JRNL->Redo();
    CHECK(!doc.JRNL->err);
    CHECK_EQ(doc.XPath<int>("count(/Root/D)"), 0);

    std::remove(path);
}

void test_journal_archive()
{
    banner("XmlJrnl::Archive");
    const char* source_path = "/tmp/xmlcls_archive_source.xml";
    const char* journal_path = "/tmp/xmlcls_archive_journal.xml";
    std::remove(source_path);
    std::remove(journal_path);
    XmlDoc doc(std::string("<Root><A/></Root>"));
    doc.CreateJournal(journal_path);
    CHECK(!doc.err && doc.JRNL);
    if (!doc.JRNL) return;
    auto root = doc.XPath<std::vector<XmlNode>>("/Root")[0];
    auto added = root.AddChild("<B/>");
    CHECK(!added.err);
    doc.Save(source_path);
    CHECK(!doc.err);
    const std::string committed = doc.XPath<std::string>("string(/Root/@STATE_JID)");
    const std::string original = doc.JRNL->XML();
    CHECK(!committed.empty());
    bool invoked = false;
    doc.JRNL->archiver = [&](std::string, std::string xml) {
        invoked = true;
        CHECK_EQ(xml, original);
        doc.JRNL->err = Error{lvl::ERR, "Archive deliberately rejected", "test"};
    };
    doc.JRNL->Archive();
    CHECK(invoked);
    CHECK(doc.JRNL->err);
    CHECK_EQ(doc.JRNL->XML(), original);
    doc.JRNL->err = {};
    std::string archived;
    doc.JRNL->archiver = [&](std::string, std::string xml) {
        archived = xml;
    };
    doc.JRNL->Archive();
    CHECK(!doc.JRNL->err);
    CHECK_EQ(archived, original);
    CHECK_EQ(doc.JRNL->XPath<int>("count(//Change)"), 1);
    CHECK_EQ(doc.JRNL->XPath<int>("count(//State[@Type='Archive'])"), 1);
    CHECK_EQ(doc.JRNL->XPath<std::string>("string((//State[@Type='Archive'])[last()]/@Note)").empty(), false);
    doc.JRNL->Prune();
    CHECK(!doc.JRNL->err);
    CHECK_EQ(doc.JRNL->XPath<int>("count(//Change)"), 0);
    CHECK_EQ(doc.JRNL->XPath<int>("count(//State[@Type='Archive'])"), 1);
    CHECK_EQ(doc.JRNL->XPath<int>("count(//State[@Type='Prune'])"), 1);
    doc.JRNL->ValidateState();
    CHECK(!doc.JRNL->err);
    CHECK(!doc.immutable);
    auto next = root.AddChild("<C/>");
    CHECK(!next.err);
    CHECK_EQ(doc.JRNL->XPath<int>("count(//Change)"), 1);
    doc.Save(source_path);
    CHECK(!doc.err);
    std::remove(source_path);
    std::remove(journal_path);
}

void test_templated_add_and_xml_element()
{
    banner("Add<Pos> / XmlElement / escaping");

    XmlDoc doc(std::string("<Root><A/></Root>"));
    CHECK(!doc.err);

    XmlNode root = require_nodes(doc, "/Root")[0];
    XmlNode a = require_nodes(doc, "/Root/A")[0];

    XmlElement element{
        {{"id", "1"}, {"description", "A & \"B\""}},
        "Item",
        "One < two & three"
    };

    XmlNode item = root.Add<Child>(element);
    print_error("Add<Child>(XmlElement)", root.err);
    CHECK(!root.err);
    CHECK(item.node != nullptr);
    CHECK_EQ(item.XPath<std::string>("@id"), std::string("1"));
    CHECK_EQ(item.XPath<std::string>("@description"), std::string("A & \"B\""));
    CHECK_EQ(item.XPath<std::string>("string(.)"), std::string("One < two & three"));

    const std::string item_xml = item.XML();
    CHECK(item_xml.find("A &amp; &quot;B&quot;") != std::string::npos);
    CHECK(item_xml.find("One &lt; two &amp; three") != std::string::npos);

    XmlNode before = a.Add<Before>(
        XmlElement{{{"id", "before"}}, "Before", ""}
    );
    CHECK(before.node != nullptr);
    CHECK(!a.err);

    XmlNode after = a.Add<After>(
        XmlElement{{{"id", "after"}}, "After", ""}
    );
    CHECK(after.node != nullptr);
    CHECK(!a.err);

    XmlNode child_xml = root.Add<Child>(std::string("<FromString/>"));
    CHECK(child_xml.node != nullptr);
    CHECK(!root.err);

    CHECK_EQ(doc.XPath<std::string>("name(/Root/*[1])"), std::string("Before"));
    CHECK_EQ(doc.XPath<std::string>("name(/Root/*[2])"), std::string("A"));
    CHECK_EQ(doc.XPath<std::string>("name(/Root/*[3])"), std::string("After"));
    CHECK_EQ(doc.XPath<int>("count(/Root/Item)"), 1);
    CHECK_EQ(doc.XPath<int>("count(/Root/FromString)"), 1);

    // Nested content is constructed through returned XmlNode objects.
    XmlNode nested = item.Add<Child>(
        XmlElement{{}, "Nested", "text & more"}
    );
    CHECK(nested.node != nullptr);
    CHECK(!item.err);
    CHECK_EQ(doc.XPath<std::string>("/Root/Item/Nested"), std::string("text & more"));

    print_xml("after templated Add mutations", doc);
}

void test_templated_move_without_journal()
{
    banner("Move<Pos> without journal");

    XmlDoc doc(std::string("<Root><A/><B/><Group/></Root>"));
    CHECK(!doc.err);

    XmlNode a = require_nodes(doc, "/Root/A")[0];
    XmlNode b = require_nodes(doc, "/Root/B")[0];
    XmlNode group = require_nodes(doc, "/Root/Group")[0];

    a.Move<After>(b);
    print_error("Move<After>", a.err);
    CHECK(!a.err);
    CHECK_EQ(doc.XPath<std::string>("name(/Root/*[1])"), std::string("B"));
    CHECK_EQ(doc.XPath<std::string>("name(/Root/*[2])"), std::string("A"));

    a.Move<Before>(b);
    print_error("Move<Before>", a.err);
    CHECK(!a.err);
    CHECK_EQ(doc.XPath<std::string>("name(/Root/*[1])"), std::string("A"));

    a.Move<Child>(group);
    print_error("Move<Child>", a.err);
    CHECK(!a.err);
    CHECK_EQ(doc.XPath<int>("count(/Root/A)"), 0);
    CHECK_EQ(doc.XPath<int>("count(/Root/Group/A)"), 1);

    print_xml("after templated Move mutations", doc);
}

void test_canonical_serialization()
{
    banner("XML(false) / XML(true) C14N 1.0");

    XmlDoc doc(std::string(
        "<Root z=\"last\" a=\"first\"><!--comment--><Empty/></Root>"
    ));
    CHECK(!doc.err);

    const std::string formatted = doc.XML(false);
    const std::string canonical = doc.XML(true);

    print_error("XmlDoc::XML(true)", doc.err);
    CHECK(!doc.err);
    CHECK(!formatted.empty());
    CHECK_EQ(canonical,
        std::string("<Root a=\"first\" z=\"last\"><Empty></Empty></Root>"));
    CHECK(canonical.find("<?xml") == std::string::npos);
    CHECK(canonical.find("comment") == std::string::npos);

    XmlNode empty = require_nodes(doc, "/Root/Empty")[0];
    CHECK_EQ(empty.XML(true), std::string("<Empty></Empty>"));
    CHECK(!empty.err);

    print_xml("formatted XML", doc);
    std::cout << "\n--- canonical XML ---\n" << canonical << '\n';
}

void test_templated_add_with_journal()
{
    banner("Add<Child>(XmlElement) journal integration");

    const char* path = "/tmp/xmlcls_test_templated_add.jrnl.xml";
    std::remove(path);

    XmlDoc doc(std::string("<Root/>"));
    CHECK(!doc.err);
    doc.CreateJournal(path);
    CHECK(doc.JRNL != nullptr);
    if (!doc.JRNL) return;
    CHECK(!doc.JRNL->err);

    XmlNode root = require_nodes(doc, "/Root")[0];
    XmlNode added = root.Add<Child>(
        XmlElement{{{"type", "test"}}, "Entry", "A & B"}
    );

    print_error("Add<Child> with journal", root.err);
    CHECK(!root.err);
    CHECK(added.node != nullptr);
    CHECK(!doc.JRNL->err);
    CHECK_EQ(doc.XPath<std::string>("/Root/Entry"), std::string("A & B"));
    CHECK_EQ(doc.JRNL->XPath<int>("count(//Change[@Type='Add'])"), 1);

    const std::string jid = added.XPath<std::string>("@JID");
    CHECK(!jid.empty());
    CHECK_EQ(doc.JRNL->XPath<std::string>(
        "(//Change[@Type='Add'])[last()]/@JID"), jid);

    print_xml("source after templated journal Add", doc);
    print_xml("journal after templated journal Add", doc.JRNL);

    std::remove(path);
}

} // namespace

int main()
{
    CHECK(std::string(XmlDoc::Version()) == XMLCLS_VERSION);
    xmlInitParser();

    test_document_xpath();
    test_node_attributes();
    test_journal_attributes();
    test_templated_add_and_xml_element();
    test_templated_move_without_journal();
    test_canonical_serialization();
    test_templated_add_with_journal();
    test_add_child_before_after_and_vectors();
    test_parse_replace_node();
    test_malformed_xml_mutations();
    test_delete_node();
    test_save_and_reload();
    test_xmljrnl_constructor_and_active_release();
    test_journal_log_modify_jid();
    test_journal_aware_mutations();
    test_journal_undo_modify();
    test_journal_delete();
    test_journal_undo_delete_middle();
    test_journal_undo_delete_first();
    test_journal_undo_delete_last();
    test_journal_undo_delete_only_child();
    test_journal_undo_delete_parent_conflict();
    test_journal_undo_add();
    test_journal_stamp_state();
    test_journal_build_jid_map_with_state();
    test_journal_state_validation();
    test_relative_journal_filename();
    test_named_move_methods_without_journal();
    test_journal_move_before();
    test_journal_move_after();
    test_journal_move_child();
    test_move_noop();
    test_xmldoc_xpath_xmlnode();
    test_xmlnode_xpath_xmlnode();
    test_journal_undo_move_conflict();
    test_journal_redo();
    test_journal_archive();
    
    xmlCleanupParser();

    std::cout << "\n========== summary ==========" << '\n';
    std::cout << passes << " check(s) passed.\n";

    if (failures) {
        std::cerr << failures << " check(s) failed.\n";
        return EXIT_FAILURE;
    }

    std::cout << "SUCCESS: All XmlCls tests passed.\n";
    return EXIT_SUCCESS;
}