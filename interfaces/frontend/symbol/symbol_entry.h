#ifndef __FRONTEND_SYMBOL_SYMBOL_ENTRY_H__
#define __FRONTEND_SYMBOL_SYMBOL_ENTRY_H__

#include <string>
#include <unordered_map>

// forward declare AST::Type to avoid including heavy headers here
/*namespace FE {
  namespace AST {
    struct Type;
  }
}*/

namespace FE::Sym
{
    class Entry
    {
        friend class EntryDeleter;

      private:
        static std::unordered_map<std::string, Entry*> entryMap;
        static void                                    clear();

      public:
        static Entry* getEntry(std::string name);

      private:
        Entry(std::string name = "NULL");
        ~Entry() = default;
        std::string name;

        /*//添加标识符属性
        FE::AST::Type* type = nullptr;   // 变量类型
        bool isConst = false;            // 是否 const
        bool isInitialized = false;      // 是否已初始化*/

      public:
        const std::string& getName();
        
        /*//添加标识符属性的getter和setter
        void setType(FE::AST::Type* t);
        FE::AST::Type* getType();

        void setInitialized(bool v);
        bool getInitialized();

        void setConst(bool v);
        bool getConst();*/
    };

    class EntryDeleter
    {
      private:
        EntryDeleter();
        ~EntryDeleter();

      public:
        EntryDeleter(const EntryDeleter&)                   = delete;
        EntryDeleter&        operator=(const EntryDeleter&) = delete;
        static EntryDeleter& getInstance();
    };
}  // namespace FE::Sym

#endif  // __FRONTEND_SYMBOL_SYMBOL_ENTRY_H__
