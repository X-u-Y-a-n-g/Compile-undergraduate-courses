#include <frontend/symbol/symbol_entry.h>
using namespace std;
using namespace FE::Sym;

unordered_map<string, Entry*> Entry::entryMap;

void Entry::clear()
{
    for (auto& [name, entry] : entryMap)
    {
        if (!entry) continue;
        delete entry;
        entry = nullptr;
    }
    entryMap.clear();
}

Entry* Entry::getEntry(string name)
{
    if (entryMap.find(name) == entryMap.end()) entryMap[name] = new Entry(name);
    return entryMap[name];
}

Entry::Entry(string name) : name(name) {}

/*//getter和setter的定义
void Entry::setType(FE::AST::Type* t) { type = t; }
FE::AST::Type* Entry::getType() { return type; }

void  Entry::setInitialized(bool v) { isInitialized = v; }
bool  Entry::getInitialized() { return isInitialized; }

void  Entry::setConst(bool v) { isConst = v; }
bool  Entry::getConst() { return isConst; }

*/

const string& Entry::getName() { return name; }

EntryDeleter::EntryDeleter() {}
EntryDeleter::~EntryDeleter() { Entry::clear(); }
EntryDeleter& EntryDeleter::getInstance()
{
    static EntryDeleter instance;
    return instance;
}
namespace
{
    EntryDeleter& instance = EntryDeleter::getInstance();
}
