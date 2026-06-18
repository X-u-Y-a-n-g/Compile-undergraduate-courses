#include <frontend/symbol/symbol_table.h>
#include <debug.h>

namespace FE::Sym
{
    void SymTable::reset_impl() { // TODO("Lab3-1: Reset symbol table"); }
        scopes.clear();
        // 初始化全局作用域
        scopes.emplace_back();
    }

    void SymTable::enterScope_impl() { // TODO("Lab3-1: Enter new scope"); }
        // 进入新作用域，在栈顶添加新的符号表
        scopes.emplace_back();
    }

    void SymTable::exitScope_impl() { // TODO("Lab3-1: Exit current scope"); }
        // 退出当前作用域，弹出栈顶符号表
        if (scopes.size() > 1) {
            scopes.pop_back();
        }
    }

    void SymTable::addSymbol_impl(Entry* entry, FE::AST::VarAttr& attr)
    {
        // (void)entry;
        // (void)attr;
        // TODO("Lab3-1: Add symbol to current scope");
        // 在当前作用域（栈顶）添加符号
        scopes.back()[entry] = attr;
    }

    FE::AST::VarAttr* SymTable::getSymbol_impl(Entry* entry)
    {
        // (void)entry;
        // TODO("Lab3-1: Get symbol from symbol table");
        // 从当前作用域开始，向外层作用域查找符号
        for (auto it = scopes.rbegin(); it != scopes.rend(); ++it) {
            auto found = it->find(entry);
            if (found != it->end()) {
                return &(found->second);
            }
        }
        return nullptr;
    }

    FE::AST::VarAttr* SymTable::getSymbolCScope_impl(Entry *entry)
    {
        // (void)entry;
        // TODO("Lab3-1: Get symbol from symbol table");
        // 只查当前作用域（栈顶）
        auto& curScope = scopes.back();
        auto found = curScope.find(entry);
        if (found != curScope.end()) {
        return &(found->second);
        }
        return nullptr;
    }

    
    bool SymTable::isGlobalScope_impl() { // TODO("Lab3-1: Check if current scope is global scope"); }
        return scopes.size() <= 1;
    }
    int SymTable::getScopeDepth_impl() { // TODO("Lab3-1: Get current scope depth"); }
        return static_cast<int>(scopes.size());
    }
}  // namespace FE::Sym
