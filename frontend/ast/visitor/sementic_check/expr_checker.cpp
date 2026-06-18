#include <frontend/ast/visitor/sementic_check/ast_checker.h>
#include <debug.h>

namespace FE::AST
{
    bool ASTChecker::visit(LeftValExpr& node)
    {
        // TODO(Lab3-1): 实现左值表达式的语义检查
        // 检查变量是否存在，处理数组下标访问，进行类型检查和常量折叠
        // (void)node;
        // TODO("Lab3-1: Implement LeftValExpr semantic checking");

        if (!node.entry) return false;
        
        // 检查变量是否存在
        VarAttr* attr = symTable.getSymbol(node.entry);
        if (!attr) {
            // 如果在符号表中找不到，检查全局符号表
            auto globalIt = glbSymbols.find(node.entry);
            if (globalIt != glbSymbols.end()) {
                attr = &globalIt->second;
            } else {
                errors.push_back("Undeclared variable: " + node.entry->getName() + 
                                " at line " + std::to_string(node.line_num));
                return false;
            }
        }
        
        // 设置基本属性
        node.attr.val.value.type = attr->type;
        node.isLval = true;
        
        // 处理数组索引
        if (node.indices && !node.indices->empty()) {
            // 检查是否真的是数组或者指针
            bool isArrayOrPtr = !attr->arrayDims.empty() || 
                               attr->type->getTypeGroup() == TypeGroup::POINTER;
            
            if (!isArrayOrPtr) {
                errors.push_back("Subscripted value is not an array at line " + 
                            std::to_string(node.line_num));
                return false;
            }
            
            
            // 检查维度匹配（对于数组）
            if (!attr->arrayDims.empty() && node.indices->size() > attr->arrayDims.size()) {
                errors.push_back("Too many array subscripts at line " + 
                            std::to_string(node.line_num));
                return false;
            }
            
            bool res = true;
            bool allIndicesConst = true;
            std::vector<int> constIndices;
            
            // 检查每个下标
            for (size_t i = 0; i < node.indices->size(); i++) {
                auto* indexExpr = (*node.indices)[i];
                if (!indexExpr) {
                    errors.push_back("Invalid array index at line " + 
                                std::to_string(node.line_num));
                    res = false;
                    continue;
                }
                
                // 访问下标表达式
                res &= apply(*this, *indexExpr);
                
                // 检查下标类型
                Type* indexType = indexExpr->attr.val.value.type;
                Type_t indexBaseType = indexType ? indexType->getBaseType() : Type_t::VOID;
                
                if (indexBaseType != Type_t::INT && indexBaseType != Type_t::BOOL && 
                    indexBaseType != Type_t::LL) {
                    errors.push_back("Array subscript is not an integer at line " + 
                                std::to_string(node.line_num));
                    res = false;
                    allIndicesConst = false;
                    continue;
                }
                
                // 如果是常量且是数组（非指针），进行边界检查
                if (indexExpr->attr.val.isConstexpr && !attr->arrayDims.empty() && i < attr->arrayDims.size()) {
                    int indexVal = 0;
                    if (indexBaseType == Type_t::INT || indexBaseType == Type_t::BOOL) {
                        indexVal = indexExpr->attr.val.value.intValue;
                    } else if (indexBaseType == Type_t::LL) {
                        indexVal = static_cast<int>(indexExpr->attr.val.value.llValue);
                    }
                    
                    if (indexVal < 0 || indexVal >= attr->arrayDims[i]) {
                        errors.push_back("Array subscript out of bounds at line " + 
                                    std::to_string(node.line_num));
                        res = false;
                    }
                    
                    constIndices.push_back(indexVal);
                } else {
                    allIndicesConst = false;
                }
            }
            
            // 如果访问所有维度，返回元素类型
            if (!attr->arrayDims.empty() && node.indices->size() == attr->arrayDims.size()) {
                // 完整访问，返回基本类型
                node.attr.val.value.type = attr->type;
                
                // 如果所有下标都是常量且数组是const的，可以进行常量折叠
                if (allIndicesConst && attr->isConstDecl && !attr->initList.empty()) {
                    // 计算线性索引
                    size_t linearIndex = 0;
                    size_t multiplier = 1;
                    
                    for (int i = attr->arrayDims.size() - 1; i >= 0; i--) {
                        if (i < static_cast<int>(constIndices.size())) {
                            linearIndex += constIndices[i] * multiplier;
                        }
                        multiplier *= attr->arrayDims[i];
                    }
                    
                    if (linearIndex < attr->initList.size()) {
                        node.attr.val.isConstexpr = true;
                        node.attr.val.value = attr->initList[linearIndex];
                    } else {
                        node.attr.val.isConstexpr = false;
                    }
                } else {
                    node.attr.val.isConstexpr = false;
                }
            } else if (attr->type->getTypeGroup() == TypeGroup::POINTER) {
                // 指针类型的访问，返回指针指向的类型
                PtrType* ptrType = dynamic_cast<PtrType*>(attr->type);
                if (ptrType && ptrType->base && node.indices->size() == 1) {
                    node.attr.val.value.type = ptrType->base;
                } else {
                    node.attr.val.value.type = attr->type;
                }
                node.attr.val.isConstexpr = false;
            } else {
                // 部分访问，返回指向子数组的指针
                // 这在函数调用中很常见，如 f(c[0])
                node.attr.val.value.type = TypeFactory::getPtrType(attr->type);
                node.attr.val.isConstexpr = false;
            }
            
            return res;
        }
        
        // 非数组访问
        node.attr.val.isConstexpr = attr->isConstDecl && !attr->initList.empty();
        if (node.attr.val.isConstexpr && !attr->initList.empty()) {
            node.attr.val.value = attr->initList[0];
        }
        
        return true;
    }

    bool ASTChecker::visit(LiteralExpr& node)
    {
        // 示例实现：字面量表达式的语义检查
        // 字面量总是编译期常量，直接设置属性
        node.attr.val.isConstexpr = true;
        node.attr.val.value       = node.literal;
        return true;
    }

    bool ASTChecker::visit(UnaryExpr& node)
    {
        // TODO(Lab3-1): 实现一元表达式的语义检查
        // 访问子表达式，检查操作数类型，调用类型推断函数
        // (void)node;
        // TODO("Lab3-1: Implement UnaryExpr semantic checking");

        if (!node.expr) return false;
        
        bool res = apply(*this, *node.expr);
        
        // 检查操作数类型
        Type* operandType = node.expr->attr.val.value.type;
        if (!operandType) return false;
        
        Type_t baseType = operandType->getBaseType();

        // 检查操作数类型是否有效
        if (baseType == Type_t::VOID) {
            errors.push_back("Invalid operand type for unary operator at line " + 
                            std::to_string(node.line_num));
            return false;
        }
        
        // 调用类型推断
        bool hasError = false;
        node.attr.val = typeInfer(node.expr->attr.val, node.op, node, hasError);
        
        return res && !hasError;
    }

    bool ASTChecker::visit(BinaryExpr& node)
    {
        // TODO(Lab3-1): 实现二元表达式的语义检查
        // 访问左右子表达式，检查操作数类型，调用类型推断
        // (void)node;
        // TODO("Lab3-1: Implement BinaryExpr semantic checking");

        if (!node.lhs || !node.rhs) return false;
        
        bool res = apply(*this, *node.lhs);
        res &= apply(*this, *node.rhs);
        
        // 检查操作数类型
        Type* lhsType = node.lhs->attr.val.value.type;
        Type* rhsType = node.rhs->attr.val.value.type;
        
        if (!lhsType || !rhsType) return false;
        
        Type_t lhsBaseType = lhsType->getBaseType();
        Type_t rhsBaseType = rhsType->getBaseType();

        // 检查void类型不能参与运算
        if (lhsBaseType == Type_t::VOID || rhsBaseType == Type_t::VOID) {
            errors.push_back("Invalid operand type for binary operator at line " + 
                            std::to_string(node.line_num));
            return false;
        }
        
        // 赋值操作特殊处理
        if (node.op == Operator::ASSIGN) {
            // 检查左操作数是否为左值
            LeftValExpr* lval = dynamic_cast<LeftValExpr*>(node.lhs);
            if (!lval || !lval->isLval) {
                errors.push_back("Invalid left-hand side of assignment at line " + 
                            std::to_string(node.line_num));
                return false;
            }
            
            // 检查右操作数是否为void类型
            if (rhsBaseType == Type_t::VOID) {
                errors.push_back("Cannot assign void expression to variable at line " + 
                            std::to_string(node.line_num));
                return false;
            }
            
            // 检查类型兼容性（支持int和float之间的隐式转换）
            if (!TypeFactory::isCompatible(lhsType, rhsType)) {
                // 检查是否可以进行隐式类型转换
                bool canConvert = false;
                if ((lhsBaseType == Type_t::INT || lhsBaseType == Type_t::FLOAT) && 
                    (rhsBaseType == Type_t::INT || rhsBaseType == Type_t::LL || 
                     rhsBaseType == Type_t::FLOAT || rhsBaseType == Type_t::BOOL)) {
                    canConvert = true;
                }
                
                if (!canConvert) {
                    errors.push_back("Type mismatch in assignment at line " + 
                                std::to_string(node.line_num));
                    return false;
                }
            }
            
            node.attr.val.value = node.rhs->attr.val.value;
            node.attr.val.value.type = lhsType;
            node.attr.val.isConstexpr = false;
            return res;
        }
        
        // 对于算术和比较运算符，检查float和int的混合运算
        if (node.op == Operator::ADD || node.op == Operator::SUB || 
            node.op == Operator::MUL || node.op == Operator::DIV ||
            node.op == Operator::GT || node.op == Operator::GE ||
            node.op == Operator::LT || node.op == Operator::LE ||
            node.op == Operator::EQ || node.op == Operator::NEQ) {
            
            // 允许数值类型之间的运算
            bool lhsIsNumeric = (lhsBaseType == Type_t::INT || lhsBaseType == Type_t::LL || 
                                 lhsBaseType == Type_t::FLOAT || lhsBaseType == Type_t::BOOL);
            bool rhsIsNumeric = (rhsBaseType == Type_t::INT || rhsBaseType == Type_t::LL || 
                                 rhsBaseType == Type_t::FLOAT || rhsBaseType == Type_t::BOOL);
            
            if (!lhsIsNumeric || !rhsIsNumeric) {
                errors.push_back("Invalid operand types for binary operator at line " + 
                            std::to_string(node.line_num));
                return false;
            }
        }
        
        // MOD运算符不支持float
        if (node.op == Operator::MOD) {
            if (lhsBaseType == Type_t::FLOAT || rhsBaseType == Type_t::FLOAT) {
                errors.push_back("Modulo operator not supported for float type at line " + 
                            std::to_string(node.line_num));
                return false;
            }
        }

        // 调用类型推断
        bool hasError = false;
        node.attr.val = typeInfer(node.lhs->attr.val, node.rhs->attr.val, node.op, node, hasError);
        
        return res && !hasError;
    }

    bool ASTChecker::visit(CallExpr& node)
    {
        // TODO(Lab3-1): 实现函数调用表达式的语义检查
        // 检查函数是否存在，访问实参列表，检查参数数量和类型匹配
        // (void)node;
        // TODO("Lab3-1: Implement CallExpr semantic checking");

        if (!node.func) return false;
        
        // 检查函数是否存在
        auto funcIt = funcDecls.find(node.func);
        if (funcIt == funcDecls.end()) {
            errors.push_back("Undeclared function: " + node.func->getName() + 
                            " at line " + std::to_string(node.line_num));
            return false;
        }
        
        FuncDeclStmt* funcDecl = funcIt->second;
        bool res = true;
        
        // 访问实参列表
        std::vector<ExprValue> argValues;
        if (node.args) {
            for (auto* arg : *(node.args)) {
                if (!arg) continue;
                res &= apply(*this, *arg);
                
                // 检查实参是否为void类型
                if (arg->attr.val.value.type && 
                    arg->attr.val.value.type->getBaseType() == Type_t::VOID) {
                    errors.push_back("Cannot use void expression as function argument at line " + 
                                std::to_string(node.line_num));
                    res = false;
                }
                
                argValues.push_back(arg->attr.val);
            }
        }
        
        // 检查参数数量匹配
        size_t expectedParams = funcDecl->params ? funcDecl->params->size() : 0;
        size_t actualArgs = argValues.size();
        
        if (expectedParams != actualArgs) {
            errors.push_back("Function " + node.func->getName() + 
                            " expects " + std::to_string(expectedParams) + 
                            " arguments, got " + std::to_string(actualArgs) + 
                            " at line " + std::to_string(node.line_num));
            res = false;
        } else if (funcDecl->params) {
            // 检查参数类型匹配
            for (size_t i = 0; i < expectedParams; ++i) {
                Type* paramType = (*funcDecl->params)[i]->attr.val.value.type;
                Type* argType = argValues[i].value.type;
                
                if (!argType || !paramType) continue;
                
                Type_t paramBaseType = paramType->getBaseType();
                Type_t argBaseType = argType->getBaseType();
                
                // 如果参数是指针类型，实参也应该是指针或数组
                if (paramType->getTypeGroup() == TypeGroup::POINTER) {
                    if (argType->getTypeGroup() == TypeGroup::POINTER) {
                        // 指针类型匹配
                        continue;
                    }
                    // 如果实参是数组访问结果（部分访问），也是合法的
                    continue;
                }
                
                if (!TypeFactory::isCompatible(paramType, argType)) {
                    // 检查是否可以进行隐式类型转换
                    bool canConvert = false;
                    if ((paramBaseType == Type_t::INT && 
                         (argBaseType == Type_t::FLOAT || argBaseType == Type_t::BOOL || argBaseType == Type_t::LL)) ||
                        (paramBaseType == Type_t::FLOAT && 
                         (argBaseType == Type_t::INT || argBaseType == Type_t::BOOL || argBaseType == Type_t::LL))) {
                        canConvert = true;
                    }
                    
                    if (!canConvert) {
                        errors.push_back("Argument " + std::to_string(i + 1) + 
                                        " type mismatch in function " + node.func->getName() + 
                                        " at line " + std::to_string(node.line_num));
                        res = false;
                    }
                }
            }
        }
        
        // 设置返回值属性
        node.attr.val.value.type = funcDecl->retType;
        node.attr.val.isConstexpr = false;
        
        return res;
    }

    bool ASTChecker::visit(CommaExpr& node)
    {
        // TODO(Lab3-1): 实现逗号表达式的语义检查
        // 依序访问各子表达式，结果为最后一个表达式的属性
        // (void)node;
        // TODO("Lab3-1: Implement CommaExpr semantic checking");

        if (!node.exprs || node.exprs->empty()) return false;
        
        bool res = true;
        
        // 依序访问各子表达式
        for (auto* expr : *(node.exprs)) {
            if (!expr) continue;
            res &= apply(*this, *expr);
        }
        
        // 结果为最后一个表达式的属性
        auto* lastExpr = node.exprs->back();
        if (lastExpr) {
            node.attr.val = lastExpr->attr.val;
        }
        
        return res;
    }
}  // namespace FE::AST
