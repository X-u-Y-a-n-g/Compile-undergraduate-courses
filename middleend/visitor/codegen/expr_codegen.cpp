#include <middleend/visitor/codegen/ast_codegen.h>

namespace ME
{
    void ASTCodeGen::visit(FE::AST::LeftValExpr& node, Module* m)
    {
        // TODO(Lab 3-2): 生成左值表达式的取址/取值 IR
        // 查找变量位置（全局或局部），处理数组下标/GEP，必要时发出load
        // (void)node;
        (void)m;
        // TODO("Lab3-2: Implement LeftValExpr IR generation");
    
        if (!node.entry) return;
        
        // 跳过数组
        // if (node.indices && !node.indices->empty()) return;
        
        // 检查是否是全局变量
        //bool isGlobal = (glbSymbols.find(node.entry) != glbSymbols.end());
        
        Operand*                     ptr     = nullptr;
        const FE::AST::VarAttr*      varAttr = nullptr;
        FE::AST::Type*               lvalTy  = node.attr.val.value.type;
        DataType                     dt      = DataType::UNK;
        DataType                     elemDt  = DataType::UNK;
        
        //首先检查局部变量
        size_t ptrReg = name2reg.getReg(node.entry);

        //如果局部变量有的话：
        if (ptrReg != static_cast<size_t>(-1))
        {
            ptr = getRegOperand(ptrReg);
            auto attrIt = reg2attr.find(ptrReg);
            if (attrIt != reg2attr.end()) varAttr = &attrIt->second;
        }
        else
        {
            //局部没找到，再查全局
            auto it = glbSymbols.find(node.entry);
            if (it != glbSymbols.end())
            {
                ptr     = getGlobalOperand(node.entry->getName());
                varAttr = &it->second;
            }
            else
            {
                ERROR("Variable not found in any scope");
            }
        }

        if (varAttr && varAttr->type)
        {
            // For scalar variables (no remaining dims), trust the symbol table type.
            if (varAttr->arrayDims.empty())
            {
                lvalTy = varAttr->type;
                node.attr.val.value.type = varAttr->type;
            }
        }

        dt = convert(lvalTy);
        elemDt = dt;
        // If the expression type is a pointer (array decayed), use its base type for element loads/GEP
        if (lvalTy && lvalTy->getTypeGroup() == FE::AST::TypeGroup::POINTER)
        {
            auto ptrType = dynamic_cast<FE::AST::PtrType*>(lvalTy);
            if (ptrType && ptrType->base) elemDt = convert(ptrType->base);
        }
        
        size_t logicalDims = varAttr ? varAttr->arrayDims.size() : 0;
        bool   isArrayParam = false;
        if (ptr && ptr->getType() == OperandType::REG)
        {
            size_t baseReg = ptr->getRegNum();
            isArrayParam   = paramPtrTab.find(baseReg) != paramPtrTab.end();
        }

        // 处理数组索引
        if (node.indices && !node.indices->empty())
        {
            // 获取数组维度信息
            std::vector<int> dims;
            if (varAttr) dims = varAttr->arrayDims;

            std::vector<Operand*> indices;
            for (auto idx : *(node.indices))
            {
                auto idxLval = dynamic_cast<FE::AST::LeftValExpr*>(idx);
                if (idxLval) idxLval->isLval = false;
                
                apply(*this, *idx, m);
                size_t idxReg = getMaxReg();
                
                DataType idxType = convert(idx->attr.val.value.type);
                if (idxType != DataType::I32)
                {
                    auto convInsts = createTypeConvertInst(idxType, DataType::I32, idxReg);
                    for (auto inst : convInsts) insert(inst);
                    idxReg = getMaxReg();
                }
                
                indices.push_back(getRegOperand(idxReg));
            }

            // 非数组参数（当作实际数组存在）需要预先补0
            if (!isArrayParam)
            {
                indices.insert(indices.begin(), getImmeI32Operand(0));
            }

            // 生成GEP指令
            size_t gepReg  = getNewRegId();
            auto   gepInst = createGEP_I32Inst(elemDt, ptr, dims, indices, gepReg);
            insert(gepInst);
            
            ptr = getRegOperand(gepReg);
        }
        lval2ptr[&node] = ptr;

        if (isArrayParam && (varAttr == nullptr || !varAttr->arrayDims.empty()))
        {
            ++logicalDims;
        }
        if (logicalDims > 0 && node.indices && node.indices->size() >= logicalDims)
        {
            switch (elemDt)
            {
                case DataType::I32: node.attr.val.value.type = FE::AST::intType; break;
                case DataType::F32: node.attr.val.value.type = FE::AST::floatType; break;
                case DataType::I1: node.attr.val.value.type = FE::AST::boolType; break;
                default: break;
            }
        }
        
        // 如果是右值使用，加载值
        if (!node.isLval)
        {
            size_t valReg = getNewRegId();
            auto loadInst = createLoadInst(elemDt, ptr, valReg);
            insert(loadInst);
            // Update AST type info to reflect the loaded element type so that downstream conversions see I32/F32.
            if (node.attr.val.value.type && node.attr.val.value.type->getTypeGroup() == FE::AST::TypeGroup::POINTER)
            {
                auto ptrType = dynamic_cast<FE::AST::PtrType*>(node.attr.val.value.type);
                if (ptrType && ptrType->base) node.attr.val.value.type = ptrType->base;
            }
        }
    }

    void ASTCodeGen::visit(FE::AST::LiteralExpr& node, Module* m)
    {
        (void)m;

        size_t reg = getNewRegId();
        switch (node.literal.type->getBaseType())
        {
            case FE::AST::Type_t::INT:
            case FE::AST::Type_t::LL:  // treat as I32
            {
                int             val  = node.literal.getInt();
                ArithmeticInst* inst = createArithmeticI32Inst_ImmeAll(Operator::ADD, val, 0, reg);  // reg = val + 0
                insert(inst);
                break;
            }
            case FE::AST::Type_t::FLOAT:
            {
                float           val  = node.literal.getFloat();
                ArithmeticInst* inst = createArithmeticF32Inst_ImmeAll(Operator::FADD, val, 0, reg);  // reg = val + 0
                insert(inst);
                break;
            }
            default: ERROR("Unsupported literal type");
        }
    }

    void ASTCodeGen::visit(FE::AST::UnaryExpr& node, Module* m)
    {
        // TODO(Lab 3-2): 生成一元运算的 IR（访问操作数、必要的类型转换、发出运算指令）
        // (void)node;
        // (void)m;
        // TODO("Lab3-2: Implement UnaryExpr IR generation");
    
        // 确保操作数作为右值处理（除非是取地址运算）
        bool needRValue = (node.op ==FE::AST::Operator::ADD) ||
            (node.op == FE::AST::Operator::SUB) ||
            (node.op == FE::AST::Operator::NOT);

        if (needRValue) {
            auto lvalExpr = dynamic_cast<FE::AST::LeftValExpr*>(node.expr);
            if (lvalExpr) lvalExpr->isLval = false;  // load operand
        }
        
        handleUnaryCalc(*node.expr, node.op, curBlock, m);

        if (node.expr && node.expr->attr.val.value.type)
        {
            node.attr.val.value.type = node.expr->attr.val.value.type;
        }
    }

    void ASTCodeGen::handleAssign(FE::AST::LeftValExpr& lhs, FE::AST::ExprNode& rhs, Module* m)
    {
        // TODO(Lab 3-2): 生成赋值语句的 IR（计算右值、类型转换、store 到左值地址）
        // (void)lhs;
        // (void)rhs;
        // (void)m;
        // TODO("Lab3-2: Implement assignment IR generation");
    
        //如果是LeftValExpr类型，需要当作右值处理
        auto rhsLval = dynamic_cast<FE::AST::LeftValExpr*>(&rhs);
        if (rhsLval)
        {
            rhsLval->isLval = false;  //右值表达式需要进行load
        }

        apply(*this, rhs, m);
        size_t rhsReg = getMaxReg();
        
        // 获取左值地址
        lhs.isLval = true;
        apply(*this, lhs, m);
        
        Operand* lhsPtr = lval2ptr[&lhs];
        if (!lhsPtr)
        {
            ERROR("Cannot get lvalue address");
        }
        
        DataType lhsType = convert(lhs.attr.val.value.type);
        DataType rhsType = convert(rhs.attr.val.value.type);
        
        // 类型转换
        if (lhsType != rhsType)
        {
            auto convInsts = createTypeConvertInst(rhsType, lhsType, rhsReg);
            for (auto inst : convInsts) insert(inst);
            rhsReg = getMaxReg();
        }
        
        auto storeInst = createStoreInst(lhsType, rhsReg, lhsPtr);
        //std::cout<<"store!!!";
        insert(storeInst);
    }

    void ASTCodeGen::handleLogicalAnd(
        FE::AST::BinaryExpr& node, FE::AST::ExprNode& lhs, FE::AST::ExprNode& rhs, Module* m)
    {
        // TODO(Lab 3-2): generate short-circuit AND basic blocks and branches

        // generate lhs operand
        auto lhsLval = dynamic_cast<FE::AST::LeftValExpr*>(&lhs);
        if (lhsLval) lhsLval->isLval = false;
        
        apply(*this, lhs, m);
        size_t lhsReg = getMaxReg();
        
        // cast lhs to i1
        DataType lhsType = convert(lhs.attr.val.value.type);
        if (lhsType != DataType::I1)
        {
            auto convInsts = createTypeConvertInst(lhsType, DataType::I1, lhsReg);
            for (auto inst : convInsts) insert(inst);
            lhsReg = getMaxReg();
        }

        // allocate temp result slot; default to false
        size_t   resultPtrReg = getNewRegId();
        Operand* resultPtr    = getRegOperand(resultPtrReg);
        insert(createAllocaInst(DataType::I1, resultPtrReg));
        insert(createStoreInst(DataType::I1, getImmeI32Operand(0), resultPtr));

        // create rhs block and merge block
        Block* rhsBlock   = createBlock();
        Block* mergeBlock = createBlock();
        
        // branch: lhs true -> rhs, false -> merge
        insert(createBranchInst(lhsReg, rhsBlock->blockId, mergeBlock->blockId));
        
        // generate rhs operand
        enterBlock(rhsBlock);
        auto rhsLval = dynamic_cast<FE::AST::LeftValExpr*>(&rhs);
        if (rhsLval) rhsLval->isLval = false;
        
        apply(*this, rhs, m);
        size_t rhsReg = getMaxReg();
        
        // cast rhs to i1
        DataType rhsType = convert(rhs.attr.val.value.type);
        if (rhsType != DataType::I1)
        {
            auto convInsts = createTypeConvertInst(rhsType, DataType::I1, rhsReg);
            for (auto inst : convInsts) insert(inst);
            rhsReg = getMaxReg();
        }
        
        // update result before jumping to merge
        insert(createStoreInst(DataType::I1, rhsReg, resultPtr));
        insert(createBranchInst(mergeBlock->blockId));
        
        // load merged result
        enterBlock(mergeBlock);
        size_t loadReg = getNewRegId();
        insert(createLoadInst(DataType::I1, resultPtr, loadReg));
        node.attr.val.value.type = FE::AST::boolType;
    }

    void ASTCodeGen::handleLogicalOr(
        FE::AST::BinaryExpr& node, FE::AST::ExprNode& lhs, FE::AST::ExprNode& rhs, Module* m)
    {
        // TODO(Lab 3-2): generate short-circuit OR basic blocks and branches

        // generate lhs operand
        auto lhsLval = dynamic_cast<FE::AST::LeftValExpr*>(&lhs);
        if (lhsLval) lhsLval->isLval = false;
        
        apply(*this, lhs, m);
        size_t lhsReg = getMaxReg();
        
        // cast lhs to i1
        DataType lhsType = convert(lhs.attr.val.value.type);
        if (lhsType != DataType::I1)
        {
            auto convInsts = createTypeConvertInst(lhsType, DataType::I1, lhsReg);
            for (auto inst : convInsts) insert(inst);
            lhsReg = getMaxReg();
        }

        // allocate temp result slot; default to true
        size_t   resultPtrReg = getNewRegId();
        Operand* resultPtr    = getRegOperand(resultPtrReg);
        insert(createAllocaInst(DataType::I1, resultPtrReg));
        insert(createStoreInst(DataType::I1, getImmeI32Operand(1), resultPtr));

        // create rhs block and merge block
        Block* rhsBlock   = createBlock();
        Block* mergeBlock = createBlock();
        
        // branch: lhs true -> merge, false -> rhs
        insert(createBranchInst(lhsReg, mergeBlock->blockId, rhsBlock->blockId));
        
        // generate rhs operand
        enterBlock(rhsBlock);
        auto rhsLval = dynamic_cast<FE::AST::LeftValExpr*>(&rhs);
        if (rhsLval) rhsLval->isLval = false;
        
        apply(*this, rhs, m);
        size_t rhsReg = getMaxReg();
        
        // cast rhs to i1
        DataType rhsType = convert(rhs.attr.val.value.type);
        if (rhsType != DataType::I1)
        {
            auto convInsts = createTypeConvertInst(rhsType, DataType::I1, rhsReg);
            for (auto inst : convInsts) insert(inst);
            rhsReg = getMaxReg();
        }
        
        // update result before jumping to merge
        insert(createStoreInst(DataType::I1, rhsReg, resultPtr));
        insert(createBranchInst(mergeBlock->blockId));
        
        // load merged result
        enterBlock(mergeBlock);
        size_t loadReg = getNewRegId();
        insert(createLoadInst(DataType::I1, resultPtr, loadReg));
        node.attr.val.value.type = FE::AST::boolType;
    }
    void ASTCodeGen::visit(FE::AST::BinaryExpr& node, Module* m)
    {
        // TODO(Lab 3-2): 生成二元表达式 IR（含赋值、逻辑与/或、算术/比较）
        // (void)node;
        // (void)m;
        // TODO("Lab3-2: Implement BinaryExpr IR generation");
    
        using namespace FE::AST;
        // 赋值
        if (node.op == FE::AST::Operator::ASSIGN)
        {
            auto lhs = dynamic_cast<LeftValExpr*>(node.lhs);
            if (lhs)
            {
                handleAssign(*lhs, *node.rhs, m);
            }
            return;
        }
        
        // 逻辑与
        if (node.op == FE::AST::Operator::AND)
        {
            handleLogicalAnd(node, *node.lhs, *node.rhs, m);
            return;
        }
        
        // 逻辑或
        if (node.op == FE::AST::Operator::OR)
        {
            handleLogicalOr(node, *node.lhs, *node.rhs, m);
            return;
        }
        // 确保左右操作数作为右值处理
        auto lhsLval = dynamic_cast<LeftValExpr*>(node.lhs);
        //确保作为右值
        if (lhsLval) lhsLval->isLval = false;

        auto rhsLval = dynamic_cast<LeftValExpr*>(node.rhs);
        //确保作为右值
        if (rhsLval) rhsLval->isLval = false;

        // 其他二元运算
        handleBinaryCalc(*node.lhs, *node.rhs, node.op, curBlock, m);
    }

    void ASTCodeGen::visit(FE::AST::CallExpr& node, Module* m)
    {
        // TODO(Lab 3-2): 生成函数调用 IR（准备参数、可选返回寄存器、发出call）
        // (void)node;
        // (void)m;
        // TODO("Lab3-2: Implement CallExpr IR generation");
    
        if (!node.func) return;
        
        std::string funcName = node.func->getName();
        
        // 查找函数声明
        DataType retType = DataType::VOID;
        std::vector<DataType> paramTypes;
    
        if (funcDecls.find(node.func) != funcDecls.end())
        {
            auto funcDecl = funcDecls.at(node.func);
            retType = convert(funcDecl->retType);
            
            // 获取参数类型
            if (funcDecl->params)
            {
                for (auto param : *(funcDecl->params))
                {
                    DataType paramType = convert(param->type);
                    // 检查是否是数组参数
                    if (param->dims && !param->dims->empty())
                    {
                        paramType = DataType::PTR;
                    }
                    paramTypes.push_back(paramType);
                }
            }
        }
        
        // 准备参数
        CallInst::argList args;
        if (node.args)
        {
            for (size_t i = 0; i < node.args->size(); ++i)
            {
                auto arg = (*node.args)[i];
                auto lvalArg = dynamic_cast<FE::AST::LeftValExpr*>(arg);
                
                // 确定期望的参数类型
                DataType expectedType = (i < paramTypes.size()) ? paramTypes[i] : DataType::UNK;
                
                if (lvalArg)
                {
                    // 如果参数期望指针类型，传递地址
                    if (expectedType == DataType::PTR)
                    {
                        lvalArg->isLval = true;
                        apply(*this, *arg, m);
                        
                        Operand* ptr = lval2ptr[lvalArg];
                        if (ptr)
                        {
                            args.push_back({DataType::PTR, ptr});
                            continue;
                        }
                    }
                    else
                    {
                        // 否则传递值
                        lvalArg->isLval = false;
                    }
                }
                
                apply(*this, *arg, m);
                size_t argReg = getMaxReg();
                DataType argType = convert(arg->attr.val.value.type);

                // 根据期望类型做必要的转换
                if (expectedType != DataType::UNK && expectedType != DataType::PTR && argType != expectedType)
                {
                    auto convInsts = createTypeConvertInst(argType, expectedType, argReg);
                    for (auto inst : convInsts) insert(inst);
                    argReg  = getMaxReg();
                    argType = expectedType;
                }
                
                args.push_back({argType, getRegOperand(argReg)});
            }
        }
        
        // 生成调用指令
        if (retType == DataType::VOID)
        {
            auto callInst = createCallInst(retType, funcName, args);
            insert(callInst);
        }
        else
        {
            size_t resReg = getNewRegId();
            auto callInst = createCallInst(retType, funcName, args, resReg);
            insert(callInst);
        }
    }

    void ASTCodeGen::visit(FE::AST::CommaExpr& node, Module* m)
    {
        // TODO(Lab 3-2): 依序生成逗号表达式每个子表达式的 IR
        // (void)node;
        // (void)m;
        // TODO("Lab3-2: Implement CommaExpr IR generation");
    
        if (!node.exprs) return;
        
        for (auto expr : *(node.exprs))
        {
            apply(*this, *expr, m);
        }
    }
}  // namespace ME
