#include <frontend/ast/visitor/sementic_check/ast_checker.h>
#include <debug.h>

namespace FE::AST
{
    bool ASTChecker::visit(ExprStmt& node)
    {
        // 示例实现：表达式语句的语义检查
        // 空表达式直接通过，否则访问内部表达式
        if (!node.expr) return true;
        return apply(*this, *node.expr);
    }

    bool ASTChecker::visit(FuncDeclStmt& node)
    {
        // TODO(Lab3-1): 实现函数声明的语义检查
        // 检查作用域，记录函数信息，处理形参和函数体，检查返回语句
        // (void)node;
        // TODO("Lab3-1: Implement FuncDeclStmt semantic checking");
        
        if (!node.entry || !node.retType) return false;
    
        // 检查函数重定义
        if (funcDecls.find(node.entry) != funcDecls.end()) {
            errors.push_back("Function redefinition: " + node.entry->getName() + 
                            " at line " + std::to_string(node.line_num));
            return false;
        }
        
        // 记录函数信息
        funcDecls[node.entry] = &node;
        
        // 检查是否为main函数
        if (node.entry->getName() == "main") {
            mainExists = true;
        }
        
        // 进入函数作用域
        symTable.enterScope();
        
        // 设置当前函数返回类型
        Type* prevRetType = curFuncRetType;
        bool prevHasReturn = funcHasReturn;
        curFuncRetType = node.retType;
        funcHasReturn = false;
        
        bool res = true;
        
        // 处理形参
        if (node.params) {
            for (auto* param : *(node.params)) {
                if (!param) continue;
                res &= apply(*this, *param);
            }
        }
        
        // 处理函数体
        if (node.body) {
            res &= apply(*this, *node.body);
        }
        
        // 检查非void函数是否有返回语句
        if (node.retType->getBaseType() != Type_t::VOID && !funcHasReturn && node.entry->getName() != "main") {
            errors.push_back("Function " + node.entry->getName() + 
                            " must return a value at line " + std::to_string(node.line_num));
            res = false;
        }
        
        // 恢复状态
        curFuncRetType = prevRetType;
        funcHasReturn = prevHasReturn;
        
        // 退出函数作用域
        symTable.exitScope();
        
        return res;
    }

    bool ASTChecker::visit(VarDeclStmt& node)
    {
        // TODO(Lab3-1): 实现变量声明语句的语义检查
        // 空声明直接通过，否则委托给变量声明处理
        // (void)node;
        // TODO("Lab3-1: Implement VarDeclStmt semantic checking");

        if (!node.decl) return true;
        return apply(*this, *node.decl);
    }

    bool ASTChecker::visit(BlockStmt& node)
    {
        // TODO(Lab3-1): 实现块语句的语义检查
        // 进入新作用域，逐条访问语句，退出作用域
        // (void)node;
        // TODO("Lab3-1: Implement BlockStmt semantic checking");
        
        // 进入新作用域
        symTable.enterScope();
        
        bool res = true;
        
        // 逐条访问语句
        if (node.stmts) {
            for (auto* stmt : *(node.stmts)) {
                if (!stmt) continue;
                res &= apply(*this, *stmt);
            }
        }
        
        // 退出作用域
        symTable.exitScope();
        
        return res;
    }

    bool ASTChecker::visit(ReturnStmt& node)
    {
        // TODO(Lab3-1): 实现返回语句的语义检查
        // 设置返回标记，检查作用域，检查返回值类型匹配
        // (void)node;
        // TODO("Lab3-1: Implement ReturnStmt semantic checking");

        // 检查是否在函数内
        if (symTable.getScopeDepth() <= 1) {
            errors.push_back("Return statement outside function at line " + 
                            std::to_string(node.line_num));
            return false;
        }
        
        // 设置返回标记
        funcHasReturn = true;
        
        bool res = true;
        
        // 检查返回值类型匹配
        if (node.retExpr) {
            res = apply(*this, *node.retExpr);
            
            Type* retType = node.retExpr->attr.val.value.type;
            Type_t retBaseType = retType->getBaseType();
            Type_t funcRetBaseType = curFuncRetType->getBaseType();
            
            // 检查是否返回void表达式
            if (retBaseType == Type_t::VOID) {
                errors.push_back("Cannot return void expression at line " + 
                            std::to_string(node.line_num));
                return false;
            }
            
            // 检查类型兼容性（支持int和float之间的隐式转换）
            if (!TypeFactory::isCompatible(curFuncRetType, retType)) {
                // 检查是否可以进行隐式类型转换
                bool canConvert = false;
                if ((funcRetBaseType == Type_t::INT && (retBaseType == Type_t::FLOAT || retBaseType == Type_t::BOOL)) ||
                    (funcRetBaseType == Type_t::FLOAT && (retBaseType == Type_t::INT || retBaseType == Type_t::BOOL))) {
                    canConvert = true;
                }
                
                if (!canConvert) {
                    errors.push_back("Return type mismatch at line " + 
                                std::to_string(node.line_num));
                    res = false;
                }
            }
        } else {
            // 检查void函数返回值
            if (curFuncRetType->getBaseType() != Type_t::VOID) {
                errors.push_back("Non-void function must return a value at line " + 
                            std::to_string(node.line_num));
                res = false;
            }
        }
        
        return res;
    }

    bool ASTChecker::visit(WhileStmt& node)
    {
        // TODO(Lab3-1): 实现while循环的语义检查
        // 检查作用域，访问条件表达式，管理循环深度，访问循环体
        // (void)node;
        // TODO("Lab3-1: Implement WhileStmt semantic checking");

        bool res = true;
        
        // 访问条件表达式
        if (node.cond) {
            res &= apply(*this, *node.cond);
            
            // 检查条件表达式类型
            Type* condType = node.cond->attr.val.value.type;
            if (condType && condType->getBaseType() == Type_t::VOID) {
                errors.push_back("Condition expression cannot be void at line " + 
                            std::to_string(node.line_num));
                res = false;
            }
        }
        
        // 管理循环深度
        loopDepth++;
        
        // 访问循环体
        if (node.body) {
            res &= apply(*this, *node.body);
        }
        
        loopDepth--;
        
        return res;
    }

    bool ASTChecker::visit(IfStmt& node)
    {
        // TODO(Lab3-1): 实现if语句的语义检查
        // 检查作用域，访问条件表达式，分别访问then和else分支
        // (void)node;
        // TODO("Lab3-1: Implement IfStmt semantic checking");

        bool res = true;
        
        // 访问条件表达式
        if (node.cond) {
            res &= apply(*this, *node.cond);
            
            // 检查条件表达式类型
            Type* condType = node.cond->attr.val.value.type;
            if (condType && condType->getBaseType() == Type_t::VOID) {
                errors.push_back("Condition expression cannot be void at line " + 
                            std::to_string(node.line_num));
                res = false;
            }
        }
        
        // 访问then分支
        if (node.thenStmt) {
            res &= apply(*this, *node.thenStmt);
        }
        
        // 访问else分支
        if (node.elseStmt) {
            res &= apply(*this, *node.elseStmt);
        }
        
        return res;
    }

    bool ASTChecker::visit(BreakStmt& node)
    {
        // TODO(Lab3-1): 实现break语句的语义检查
        // 检查是否在循环内使用
        // (void)node;
        // TODO("Lab3-1: Implement BreakStmt semantic checking");

        // 检查是否在循环内使用
        if (loopDepth == 0) {
            errors.push_back("Break statement outside loop at line " + 
                            std::to_string(node.line_num));
            return false;
        }
        
        return true;
    }

    bool ASTChecker::visit(ContinueStmt& node)
    {
        // TODO(Lab3-1): 实现continue语句的语义检查
        // 检查是否在循环内使用
        // (void)node;
        // TODO("Lab3-1: Implement ContinueStmt semantic checking");

        // 检查是否在循环内使用
        if (loopDepth == 0) {
            errors.push_back("Continue statement outside loop at line " + 
                            std::to_string(node.line_num));
            return false;
        }
        
        return true;
    }

    bool ASTChecker::visit(ForStmt& node)
    {
        // TODO(Lab3-1): 实现for循环的语义检查
        // 检查作用域，访问初始化、条件、步进表达式，管理循环深度
        // (void)node;
        // TODO("Lab3-1: Implement ForStmt semantic checking");

        // 进入新作用域（for循环的初始化变量作用域）
        symTable.enterScope();
        
        bool res = true;
        
        // 访问初始化语句
        if (node.init) {
            res &= apply(*this, *node.init);
        }
        
        // 访问条件表达式
        if (node.cond) {
            res &= apply(*this, *node.cond);
            
            // 检查条件表达式类型
            Type* condType = node.cond->attr.val.value.type;
            if (condType && condType->getBaseType() == Type_t::VOID) {
                errors.push_back("Condition expression cannot be void at line " + 
                            std::to_string(node.line_num));
                res = false;
            }
        }
        
        // 访问步进表达式
        if (node.step) {
            res &= apply(*this, *node.step);
        }
        
        // 管理循环深度
        loopDepth++;
        
        // 访问循环体
        if (node.body) {
            res &= apply(*this, *node.body);
        }
        
        loopDepth--;
        
        // 退出作用域
        symTable.exitScope();
        
        return res;
    }
}  // namespace FE::AST
