#include <frontend/ast/ast_defs.h>
#include <debug.h>
#include <sstream>

std::ostream& operator<<(std::ostream& os, FE::AST::Operator op)
{
    switch (op)
    {
#define X(name, lname, idx) \
    case FE::AST::Operator::name: return os << #lname;
        AST_OPERATOR_DECL
#undef X
        default: return os << "UNKNOWN OPERATOR";
    }
}

std::string toString(FE::AST::Operator op)
{
    std::stringstream ss;
    ss << op;
    return ss.str();
}

namespace FE::AST
{
    Type* voidType  = nullptr;
    Type* boolType  = nullptr;
    Type* intType   = nullptr;
    Type* llType    = nullptr;
    Type* floatType = nullptr;

    std::array<Type*, maxTypeIdx + 1>                        TypeFactory::baseTypes = {nullptr};
    std::map<TypeFactory::PtrBase_t, TypeFactory::PtrType_t> TypeFactory::ptrTypeMap;

    TypeFactory::TypeFactory()
    {
#define X(name, lname, idx) baseTypes[idx] = new BasicType(Type_t::name);
        AST_BASETYPE_DECL
#undef X

        voidType  = getBasicType(Type_t::VOID);
        boolType  = getBasicType(Type_t::BOOL);
        intType   = getBasicType(Type_t::INT);
        llType    = getBasicType(Type_t::LL);
        floatType = getBasicType(Type_t::FLOAT);
    }

    TypeFactory::~TypeFactory()
    {
        for (auto& [k, v] : ptrTypeMap)
        {
            if (!v) continue;
            delete v;
            v = nullptr;
        }
        ptrTypeMap.clear();
        for (auto& t : baseTypes)
        {
            if (!t) continue;
            delete t;
            t = nullptr;
        }
    }

    Type* TypeFactory::getBasicType(Type_t t) { return baseTypes[static_cast<size_t>(t)]; }
    Type* TypeFactory::getPtrType(Type* t)
    {
        if (!t) return nullptr;
        auto it = ptrTypeMap.find(t);
        if (it != ptrTypeMap.end()) return it->second;
        Type* ptype   = new PtrType(t);
        ptrTypeMap[t] = ptype;
        return ptype;
    }

    TypeFactory& tf = TypeFactory::getInstance();

    VarValue::Proxy::operator bool() const
    {
        ASSERT(obj->type == boolType);
        return obj->boolValue;
    }

    VarValue::Proxy::operator int() const
    {
        ASSERT(obj->type == intType);
        return obj->intValue;
    }

    VarValue::Proxy::operator long long() const
    {
        ASSERT(obj->type == llType);
        return obj->llValue;
    }

    VarValue::Proxy::operator float() const
    {
        ASSERT(obj->type == floatType);
        return obj->floatValue;
    }

    bool TypeFactory::isCompatible(Type* target, Type* source)
    {
        if (!target || !source) return false;
        
        // 相同类型兼容
        if (target == source) return true;
        
        Type_t targetBase = target->getBaseType();
        Type_t sourceBase = source->getBaseType();
        
        // void 类型不兼容其他类型
        if (targetBase == Type_t::VOID || sourceBase == Type_t::VOID) {
            return targetBase == sourceBase;
        }
        
        // 数值类型之间可以隐式转换（int, bool, long long, float）
        if ((targetBase == Type_t::INT || targetBase == Type_t::BOOL || 
             targetBase == Type_t::LL || targetBase == Type_t::FLOAT) &&
            (sourceBase == Type_t::INT || sourceBase == Type_t::BOOL || 
             sourceBase == Type_t::LL || sourceBase == Type_t::FLOAT)) {
            return true;
        }
        
        // 指针类型检查
        if (target->getTypeGroup() == TypeGroup::POINTER && 
            source->getTypeGroup() == TypeGroup::POINTER) {
            PtrType* targetPtr = static_cast<PtrType*>(target);
            PtrType* sourcePtr = static_cast<PtrType*>(source);
            return isCompatible(targetPtr->base, sourcePtr->base);
        }
        
        return false;
    }
}  // namespace FE::AST
