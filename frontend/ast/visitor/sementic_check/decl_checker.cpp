#include <frontend/ast/visitor/sementic_check/ast_checker.h>
#include <debug.h>

namespace FE::AST
{
    // 将编译期常量转换为目标声明类型，确保常量折叠使用正确的数值与类型
    static VarValue convertConstValue(Type* targetType, const VarValue& src)
    {
        if (!targetType) return src;

        VarValue converted;
        switch (targetType->getBaseType())
        {
            case Type_t::INT: converted = VarValue(src.getInt()); break;
            case Type_t::LL: converted = VarValue(src.getLL()); break;
            case Type_t::FLOAT: converted = VarValue(src.getFloat()); break;
            case Type_t::BOOL: converted = VarValue(src.getBool()); break;
            default: converted = src; break;
        }
        converted.type = targetType;
        return converted;
    }

    // 辅助函数：计算数组总元素数
    static size_t calcArraySize(const std::vector<int>& dims)
    {
        if (dims.empty()) return 0;
        size_t total = 1;
        for (int dim : dims) {
            if (dim <= 0) return 0;
            total *= dim;
        }
        return total;
    }

    // 辅助函数：展平初始化列表
    static bool flattenInitList(
        DeclNode* init,
        std::vector<VarValue>& flatValues,
        std::vector<std::string>& errors,
        int lineNum)
    {
        if (!init) return true;
        
        if (auto* initializer = dynamic_cast<Initializer*>(init)) {
            if (initializer->init_val) {
                // 如果是表达式，添加其值
                if (initializer->attr.val.isConstexpr) {
                    flatValues.push_back(initializer->attr.val.value);
                } else {
                    // 非常量表达式也需要记录（用于非const数组）
                    flatValues.push_back(initializer->attr.val.value);
                }
            }
            return true;
        }
        
        if (auto* initList = dynamic_cast<InitializerList*>(init)) {
            if (initList->init_list) {
                for (auto* subInit : *(initList->init_list)) {
                    if (!flattenInitList(subInit, flatValues, errors, lineNum)) {
                        return false;
                    }
                }
            }
            return true;
        }
        
        return true;
    }

    // 辅助函数：递归检查嵌套初始化列表
    static bool checkNestedInit(
        DeclNode* init,
        const std::vector<int>& dims,
        size_t dimIdx,
        size_t& elementCount,
        size_t maxElements,
        std::vector<VarValue>& flatValues,
        Type* baseType,
        bool isConstDecl,
        std::vector<std::string>& errors,
        int lineNum)
    {
        if (!init) return true;
        
        // 如果是单个初始化器（标量）
        if (auto* initializer = dynamic_cast<Initializer*>(init)) {
            if (elementCount >= maxElements) {
                //errors.push_back("Too many initializers for array at line " + 
                           // std::to_string(lineNum));
                return false;
            }
            
            if (initializer->init_val) {
                // 检查类型兼容性
                Type* initType = initializer->attr.val.value.type;
                Type_t initBaseType = initType ? initType->getBaseType() : Type_t::VOID;
                Type_t targetBaseType = baseType->getBaseType();
                
                // 允许void类型（表示未初始化，将被填充为0）
                if (initBaseType == Type_t::VOID) {
                    // 添加默认值
                    VarValue zeroVal;
                    if (baseType->getBaseType() == Type_t::INT) {
                        zeroVal = VarValue(0);
                    } else if (baseType->getBaseType() == Type_t::FLOAT) {
                        zeroVal = VarValue(0.0f);
                    } else {
                        zeroVal = VarValue(false);
                    }
                    zeroVal.type = baseType;
                    flatValues.push_back(zeroVal);
                    elementCount++;
                    return true;
                }
                
                // 检查是否可以进行隐式类型转换
                bool compatible = TypeFactory::isCompatible(baseType, initType);
                if (!compatible) {
                    bool canConvert = false;
                    if ((targetBaseType == Type_t::INT && 
                         (initBaseType == Type_t::FLOAT || initBaseType == Type_t::BOOL)) ||
                        (targetBaseType == Type_t::FLOAT && 
                         (initBaseType == Type_t::INT || initBaseType == Type_t::BOOL))) {
                        canConvert = true;
                    }
                    
                    if (!canConvert) {
                        errors.push_back("Type mismatch in array initialization at line " + 
                                    std::to_string(lineNum));
                        return false;
                    }
                }
                
                // 对于const数组，必须是常量表达式
                if (isConstDecl && !initializer->attr.val.isConstexpr) {
                    errors.push_back("Const array must be initialized with constant expressions at line " + 
                                std::to_string(lineNum));
                    return false;
                }
                
                flatValues.push_back(initializer->attr.val.value);
            }else {
                // 空初始化器，添加默认值
                VarValue zeroVal;
                if (baseType->getBaseType() == Type_t::INT) {
                    zeroVal = VarValue(0);
                } else if (baseType->getBaseType() == Type_t::FLOAT) {
                    zeroVal = VarValue(0.0f);
                } else {
                    zeroVal = VarValue(false);
                }
                zeroVal.type = baseType;
                flatValues.push_back(zeroVal);
            }
            
            elementCount++;
            return true;
        }
        
        // 如果是初始化列表
        if (auto* initList = dynamic_cast<InitializerList*>(init)) {
            // 空初始化列表 {} - 填充0到当前维度
            if (!initList->init_list || initList->init_list->empty()) {
                // 计算需要填充多少个0
                size_t fillCount = 1;
                for (size_t i = dimIdx; i < dims.size(); i++) {
                    fillCount *= dims[i];
                }
                
                // 确保不超过最大元素数
                size_t actualFillCount = std::min(fillCount, maxElements - elementCount);
                
                // 填充0值
                for (size_t i = 0; i < actualFillCount; i++) {
                    VarValue zeroVal;
                    if (baseType->getBaseType() == Type_t::INT) {
                        zeroVal = VarValue(0);
                    } else if (baseType->getBaseType() == Type_t::FLOAT) {
                        zeroVal = VarValue(0.0f);
                    } else {
                        zeroVal = VarValue(false);
                    }
                    zeroVal.type = baseType;
                    flatValues.push_back(zeroVal);
                    elementCount++;
                }
                
                return true;
            }
            
            // 计算当前维度应该填充多少元素
            size_t currentDimSize = (dimIdx < dims.size()) ? dims[dimIdx] : 1;
            size_t subArraySize = 1;
            for (size_t i = dimIdx + 1; i < dims.size(); i++) {
                subArraySize *= dims[i];
            }
            
            size_t startCount = elementCount;
            size_t targetCount = startCount + currentDimSize * subArraySize;
            
            if (targetCount > maxElements) {
                targetCount = maxElements;
            }
            
            // 处理子初始化器
            for (auto* subInit : *(initList->init_list)) {
                if (elementCount >= maxElements) {
                    break;
                }
                
                // 如果当前在最后一维，直接填充
                if (dimIdx >= dims.size() - 1) {
                    if (!checkNestedInit(subInit, dims, dimIdx + 1, elementCount, 
                                       targetCount, flatValues, baseType, 
                                       isConstDecl, errors, lineNum)) {
                        return false;
                    }
                } else {
                    // 递归处理子数组
                    size_t beforeCount = elementCount;
                    
                    if (!checkNestedInit(subInit, dims, dimIdx + 1, elementCount, 
                                       targetCount, flatValues, baseType, 
                                       isConstDecl, errors, lineNum)) {
                        return false;
                    }
                    
                    // 对齐到下一个子数组
                    size_t filled = elementCount - beforeCount;
                    size_t remainder = filled % subArraySize;
                    if (remainder != 0 && elementCount < targetCount) {
                        // 填充0到子数组结尾
                        size_t padding = subArraySize - remainder;
                        for (size_t i = 0; i < padding && elementCount < targetCount; i++) {
                            VarValue zeroVal;
                            if (baseType->getBaseType() == Type_t::INT) {
                                zeroVal = VarValue(0);
                            } else if (baseType->getBaseType() == Type_t::FLOAT) {
                                zeroVal = VarValue(0.0f);
                            } else {
                                zeroVal = VarValue(false);
                            }
                            zeroVal.type = baseType;
                            flatValues.push_back(zeroVal);
                            elementCount++;
                        }
                    }
                }
            }
            
            // 如果没有填满当前维度，填充0
            while (elementCount < targetCount) {
                VarValue zeroVal;
                if (baseType->getBaseType() == Type_t::INT) {
                    zeroVal = VarValue(0);
                } else if (baseType->getBaseType() == Type_t::FLOAT) {
                    zeroVal = VarValue(0.0f);
                } else {
                    zeroVal = VarValue(false);
                }
                zeroVal.type = baseType;
                flatValues.push_back(zeroVal);
                elementCount++;
            }
            
            return true;
        }
        
        return true;
    }

    bool ASTChecker::visit(Initializer& node)
    {
        // 示例实现：单个初始化器的语义检查
        // 1) 访问初始化值表达式
        // 2) 将子表达式的属性拷贝到当前节点
        if (!node.init_val) {
            // 允许空初始化器（用于数组的默认初始化）
            // 设置一个默认的void类型，表示这是一个占位符
            node.attr.val.isConstexpr = false;
            node.attr.val.value.type = voidType;
            return true;
        }
        
        bool res  = apply(*this, *node.init_val);
        node.attr = node.init_val->attr;
        return res;
    }

    bool ASTChecker::visit(InitializerList& node)
    {
        // 示例实现：初始化器列表的语义检查
        // 遍历列表中的每个初始化器并逐个访问
        if (!node.init_list) return true;
        bool res = true;
        for (auto* init : *(node.init_list))
        {
            if (!init) continue;
            res &= apply(*this, *init);
        }
        return res;
    }

    bool ASTChecker::visit(VarDeclarator& node)
    {
        // TODO(Lab3-1): 实现变量声明器的语义检查
        // 访问左值表达式，同步属性，处理初始化器（如果有）
        // (void)node;
        // TODO("Lab3-1: Implement VarDeclarator semantic checking");

        if (!node.lval) return false;
        
        // 访问左值表达式
        bool res = apply(*this, *node.lval);
        
        // 同步属性
        node.attr = node.lval->attr;
        
        // 处理初始化器
        if (node.init) {
            res &= apply(*this, *node.init);
            
            // 如果有初始化器，检查类型兼容性
            if (node.lval->attr.val.value.type && node.init->attr.val.value.type) {
                Type* lvalType = node.lval->attr.val.value.type;
                Type* initType = node.init->attr.val.value.type;
                Type_t initBaseType = initType->getBaseType();
                
                // 动态转换检查是否是 Initializer（单个初始化器）
                Initializer* singleInit = dynamic_cast<Initializer*>(node.init);
                
                // 检查是否试图用void表达式初始化变量
                // 注意：这里的VOID不是空初始化列表的占位符，而是真正的void返回值
                if (initBaseType == Type_t::VOID && singleInit && singleInit->init_val) {
                    errors.push_back("Cannot initialize variable with void expression at line " + 
                                std::to_string(node.line_num));
                    return false;
                }
                
                // 跳过空初始化器的占位符检查（init_val为空的情况）
                if (initBaseType == Type_t::VOID && singleInit && !singleInit->init_val) {
                    return res;
                }

                // 检查类型兼容性（允许隐式转换）
                if (!TypeFactory::isCompatible(lvalType, initType)) {
                    Type_t lvalBaseType = lvalType->getBaseType();
                    
                    bool canConvert = false;
                    // 允许 INT/LL/BOOL/FLOAT 之间的转换
                    if ((lvalBaseType == Type_t::INT || lvalBaseType == Type_t::FLOAT) && 
                        (initBaseType == Type_t::INT || initBaseType == Type_t::LL || 
                         initBaseType == Type_t::FLOAT || initBaseType == Type_t::BOOL)) {
                        canConvert = true;
                    }
                    
                    if (!canConvert) {
                        errors.push_back("Type mismatch in initialization at line " + 
                                    std::to_string(node.line_num));
                        res = false;
                    }
                }
                
                // 如果初始化器是常量表达式，设置变量属性
                if (node.init->attr.val.isConstexpr) {
                    VarValue converted = convertConstValue(lvalType, node.init->attr.val.value);
                    node.attr.val.isConstexpr = true;
                    node.attr.val.value = converted;
                    node.attr.val.value.type = lvalType;
                }
            }
        }
        
        return res;
    }

    bool ASTChecker::visit(ParamDeclarator& node)
    {
        // TODO(Lab3-1): 实现函数形参的语义检查
        // 检查形参重定义，处理数组形参的类型退化，将形参加入符号表
        // (void)node;
        // TODO("Lab3-1: Implement ParamDeclarator semantic checking");

        if (!node.entry || !node.type) return false;
    
        // 检查形参重定义（在当前作用域）
        if (symTable.getSymbolCScope(node.entry)) {
            errors.push_back("Parameter redefinition: " + node.entry->getName() + 
                            " at line " + std::to_string(node.line_num));
            return false;
        }
        
        // 处理数组形参的类型退化为指针
        Type* paramType = node.type;
        if (node.dims && !node.dims->empty()) {
            // 数组参数退化为指针类型
            paramType = TypeFactory::getPtrType(node.type);
        }
        
        // 设置属性
        node.attr.val.value.type = paramType;
        node.attr.val.isConstexpr = false;
        
        // 创建参数属性
        VarAttr paramAttr;
        paramAttr.type = paramType;
        paramAttr.isConstDecl = false;
        paramAttr.scopeLevel = symTable.getScopeDepth() - 1;
        
        // 将形参加入符号表
        symTable.addSymbol(node.entry, paramAttr);
        
        return true;
    }

    bool ASTChecker::visit(VarDeclaration& node)
    {
        // TODO(Lab3-1): 实现变量声明的语义检查
        // 遍历声明列表，检查重定义，处理数组维度和初始化，将符号加入符号表
        // (void)node;
        // TODO("Lab3-1: Implement VarDeclaration semantic checking");

        if (!node.type || !node.decls) return false;
        
        bool res = true;
        
        for (auto* declarator : *(node.decls)) {
            if (!declarator || !declarator->lval) continue;
            
            // 检查是否为左值表达式
            LeftValExpr* lval = dynamic_cast<LeftValExpr*>(declarator->lval);
            if (!lval) {
                errors.push_back("Invalid declarator at line " + 
                            std::to_string(declarator->line_num));
                res = false;
                continue;
            }
            
            // 检查重定义（仅在当前作用域）
            bool redefined = false;
            if (symTable.getScopeDepth() == 1) {
                // 全局作用域，检查是否已存在
                if (glbSymbols.find(lval->entry) != glbSymbols.end()) {
                    redefined = true;
                }
            } else {
                // 局部作用域，检查当前层是否重定义
                if (symTable.getSymbolCScope(lval->entry)) {
                    redefined = true;
                }
            }
            
            if (redefined) {
                errors.push_back("Variable redefinition: " + lval->entry->getName() + 
                            " at line " + std::to_string(declarator->line_num));
                res = false;
                continue;
            }
            
            // 处理数组维度
            std::vector<int> arrayDims;
            bool isArray = false;
            
            if (lval->indices && !lval->indices->empty()) {
                isArray = true;
                for (auto* dimExpr : *(lval->indices)) {
                    if (!dimExpr) {
                        errors.push_back("Invalid array dimension at line " + 
                                    std::to_string(lval->line_num));
                        res = false;
                        continue;
                    }
                    
                    // 维度必须是常量表达式
                    bool dimRes = apply(*this, *dimExpr);
                    res &= dimRes;
                    
                    if (!dimExpr->attr.val.isConstexpr) {
                        errors.push_back("Array dimension must be constant at line " + 
                                    std::to_string(lval->line_num));
                        res = false;
                        continue;
                    }
                    
                    int dimSize = 0;
                    Type_t dimType = dimExpr->attr.val.value.type->getBaseType();
                    
                    if (dimType == Type_t::INT || dimType == Type_t::BOOL) {
                        dimSize = dimExpr->attr.val.value.intValue;
                    } else if (dimType == Type_t::LL) {
                        dimSize = static_cast<int>(dimExpr->attr.val.value.llValue);
                    } else if (dimType == Type_t::FLOAT) {
                        dimSize = static_cast<int>(dimExpr->attr.val.value.floatValue);
                    }
                    
                    if (dimSize <= 0) {
                        errors.push_back("Array dimension must be positive at line " + 
                                    std::to_string(lval->line_num));
                        res = false;
                        continue;
                    }
                    
                    arrayDims.push_back(dimSize);
                }
            }

            // 设置变量类型
            Type* varType = node.type;            
            // 创建变量属性
            VarAttr varAttr;
            varAttr.type = varType;
            varAttr.isConstDecl = node.isConstDecl;
            varAttr.scopeLevel = symTable.getScopeDepth() - 1;
            varAttr.arrayDims = arrayDims;
            
            // 处理数组初始化
            if (isArray && declarator->init) {
                bool res = apply(*this, *(declarator->init));
                size_t totalElements = calcArraySize(arrayDims);

                // 先检查：初始化列表中显式元素总数不能超过数组元素总数
                if (totalElements > 0) {
                    std::vector<VarValue> explicitValues;
                    std::vector<std::string> tmpErrors;
                    flattenInitList(
                        declarator->init,
                        explicitValues,
                        tmpErrors,
                        declarator->line_num
                    );
                    if (explicitValues.size() > totalElements) {
                        errors.push_back("Too many initializers for array at line " +
                                         std::to_string(declarator->line_num));
                        res = false;
                        return false;
                    }
                }

                std::vector<VarValue> flatValues;
                size_t elementCount = 0;
                
                // 递归检查初始化列表
                bool initRes = checkNestedInit(
                    declarator->init,
                    arrayDims,
                    0,
                    elementCount,
                    totalElements,
                    flatValues,
                    varType,
                    node.isConstDecl,
                    errors,
                    declarator->line_num
                );
                
                res &= initRes;
                
                // 填充剩余的0
                while (flatValues.size() < totalElements) {
                    VarValue zeroVal;
                    if (varType->getBaseType() == Type_t::INT) {
                        zeroVal = VarValue(0);
                    } else if (varType->getBaseType() == Type_t::FLOAT) {
                        zeroVal = VarValue(0.0f);
                    } else {
                        zeroVal = VarValue(false);
                    }
                    zeroVal.type = varType;
                    flatValues.push_back(zeroVal);
                }
                
                varAttr.initList = flatValues;
            }
            
            // 先将变量加入符号表，这样在处理初始化器时就能找到变量
            symTable.addSymbol(lval->entry, varAttr);
            if (symTable.isGlobalScope()) {
                glbSymbols[lval->entry] = varAttr;
            }
            
            // 设置左值属性
            lval->attr.val.value.type = varType;
            lval->attr.val.isConstexpr = node.isConstDecl;
            lval->isLval = true;
            
            // 如果不是数组，按照之前的逻辑处理
            if (!isArray) {
                // 访问声明器
                res &= apply(*this, *declarator);
                
                // 如果是const声明，必须有初始化器
                if (node.isConstDecl && !declarator->init) {
                    errors.push_back("Const variable must be initialized: " + 
                                lval->entry->getName() + " at line " + 
                                std::to_string(declarator->line_num));
                    res = false;
                    continue;
                }
                
                // 如果有初始化器，更新属性
                if (declarator->init && declarator->init->attr.val.isConstexpr) {
                    varAttr.initList.push_back(convertConstValue(varType, declarator->init->attr.val.value));
                    
                    // 重新更新符号表中的属性
                    symTable.addSymbol(lval->entry, varAttr);
                    if (symTable.isGlobalScope()) {
                        glbSymbols[lval->entry] = varAttr;
                    }
                }
            }
        }
        
        return res;
    }
}  // namespace FE::AST
