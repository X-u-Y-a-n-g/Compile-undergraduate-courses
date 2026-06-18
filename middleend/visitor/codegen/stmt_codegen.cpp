#include <middleend/visitor/codegen/ast_codegen.h>

namespace ME
{
    void ASTCodeGen::visit(FE::AST::ExprStmt& node, Module* m)
    {
        if (!node.expr) return;
        apply(*this, *node.expr, m);
    }

    void ASTCodeGen::visit(FE::AST::FuncDeclStmt& node, Module* m)
    {
        // TODO(Lab 3-2): 生成函数定义 IR（形参、入口/结束基本块、返回补丁）
        // 设置函数返回类型与参数寄存器，创建基本块骨架，并生成函数体
        // (void)node;
        // (void)m;
        // TODO("Lab3-2: Implement FuncDeclStmt IR generation");

        DataType retType = convert(node.retType);
        std::string funcName = node.entry->getName();
        // 每个函数单独维护的属性表需要重置
        reg2attr.clear();
        paramPtrTab.clear();
        lval2ptr.clear();

        // 准备参数列表
        FuncDefInst::argList argRegs;
        if (node.params)
        {
            for (auto param : *(node.params))
            {
                DataType paramType = convert(param->type);

                // 检查是否是数组参数（通过dims 是否存在）
                bool isArrayParam = (param->dims && !param->dims->empty());
                if (isArrayParam)
                {
                    paramType = DataType::PTR;
                }

                argRegs.push_back({paramType, nullptr});
            }
        }

        // 创建函数定义
        auto funcDef = new FuncDefInst(retType, funcName, argRegs);
        auto func = new Function(funcDef);
        m->functions.push_back(func);

        enterFunc(func);
        pendingEntryAllocas.clear();

        // 创建入口基本块
        Block* entryBlock = createBlock();
        enterBlock(entryBlock);

        // 为参数分配寄存器并存储
        name2reg.enterScope();
        if (node.params)
        {
            for (size_t i = 0; i < node.params->size(); ++i)
            {
                auto param = (*node.params)[i];
                DataType paramType = funcDef->argRegs[i].first; 
                
                size_t paramReg = getNewRegId();
                funcDef->argRegs[i].second = getRegOperand(paramReg);

                auto extractConstDim = [this](FE::AST::ExprNode* expr, int& out) -> bool {
                    if (!expr) return false;
                    if (expr->attr.val.isConstexpr)
                    {
                        out = expr->attr.val.value.getInt();
                        return true;
                    }
                    if (auto lit = dynamic_cast<FE::AST::LiteralExpr*>(expr))
                    {
                        out = lit->literal.getInt();
                        return true;
                    }
                    if (auto lv = dynamic_cast<FE::AST::LeftValExpr*>(expr))
                    {
                        if (lv->entry)
                        {
                            auto glbIt = glbSymbols.find(lv->entry);
                            if (glbIt != glbSymbols.end() && glbIt->second.isConstDecl && !glbIt->second.initList.empty())
                            {
                                out = glbIt->second.initList[0].getInt();
                                return true;
                            }
                        }
                    }
                    return false;
                };

                std::vector<int> paramDims;
                if (param->dims)
                {
                    for (size_t dimIdx = 0; dimIdx < param->dims->size(); ++dimIdx)
                    {
                        int dimSize = 0;
                        if (!extractConstDim((*param->dims)[dimIdx], dimSize)) continue;

                        if (dimIdx == 0) continue;  // first dimension decays into the pointer itself
                        paramDims.push_back(dimSize);
                    }
                }
                FE::AST::VarAttr paramAttr(param->type, false);
                paramAttr.arrayDims = paramDims;
                
                bool isArrayParam = (paramType == DataType::PTR);
                
                if (isArrayParam)
                {
                    name2reg.addSymbol(param->entry, paramReg);
                    paramPtrTab[paramReg] = true;
                    reg2attr[paramReg]    = paramAttr;
                }
                else
                {                  
                    size_t ptrReg = getNewRegId();
                    auto allocaInst = createAllocaInst(paramType, ptrReg);
                    insert(allocaInst);
                                     
                    auto storeInst = createStoreInst(paramType, paramReg, getRegOperand(ptrReg));
                    insert(storeInst);
                    
                    name2reg.addSymbol(param->entry, ptrReg);
                    reg2attr[ptrReg] = paramAttr;
                }
            }
        }

        if (node.body)
        {
            apply(*this, *node.body, m);
        }

        // 添加返回补丁（如果需要）
        if (curBlock->insts.empty() || !curBlock->insts.back()->isTerminator())
        {
            if (retType == DataType::VOID)
            {
                insert(createRetInst());
            }
            else
            {
                // 不要使用未定义的立即数，让后续优化pass处理这种不可达代码
                // 或者返回undef/0
                if (retType == DataType::I32)
                {
                    insert(createRetInst(0));
                }
                else if (retType == DataType::F32)
                {
                    insert(createRetInst(0.0f));
                }
            }
        }

        // 一次性把延迟收集的 alloca 插入到 entry block alloca 区域，避免反复 insert 的 O(N^2)
        flushEntryAllocas();

        name2reg.exitScope();
        exitBlock();
        exitFunc();
    }

    void ASTCodeGen::visit(FE::AST::VarDeclStmt& node, Module* m)
    {
        // TODO(Lab 3-2): 生成变量声明语句 IR（局部变量分配、初始化）
        // (void)node;
        // (void)m;
        // TODO("Lab3-2: Implement VarDeclStmt IR generation");
        apply(*this, *node.decl, m);
    }

    void ASTCodeGen::visit(FE::AST::BlockStmt& node, Module* m)
    {
        // TODO(Lab 3-2): 生成语句块 IR（作用域管理，顺序生成子语句）
        // (void)node;
        // (void)m;
        // TODO("Lab3-2: Implement BlockStmt IR generation");
    
        name2reg.enterScope();
        
        if (node.stmts)
        {
            for (auto stmt : *(node.stmts))
            {
                apply(*this, *stmt, m);
            }
        }
        
        name2reg.exitScope();
    }

    void ASTCodeGen::visit(FE::AST::ReturnStmt& node, Module* m)
    {
        // TODO(Lab 3-2): 生成 return 语句 IR（可选返回值与类型转换）
        // (void)node;
        // (void)m;
        // TODO("Lab3-2: Implement ReturnStmt IR generation");
    
        if (!node.retExpr)
        {
            insert(createRetInst());
            return;
        }

        apply(*this, *node.retExpr, m);
        size_t retReg = getMaxReg();
        
        DataType retType = convert(node.retExpr->attr.val.value.type);
        DataType funcRetType = curFunc->funcDef->retType;
        
        // 如果返回表达式是左值，需要load
        auto lvalExpr = dynamic_cast<FE::AST::LeftValExpr*>(node.retExpr);
        if (lvalExpr && !lvalExpr->isLval)
        {
            // 值已经被load了，直接使用
        }
        else if (lvalExpr && lvalExpr->isLval)
        {
            // 需要load值
            Operand* ptr = lval2ptr[lvalExpr];
            if (ptr)
            {
                size_t loadReg = getNewRegId();
                auto loadInst = createLoadInst(retType, ptr, loadReg);
                insert(loadInst);
                retReg = loadReg;
            }
        }
        
        // 类型转换
        if (retType != funcRetType)
        {
            auto convInsts = createTypeConvertInst(retType, funcRetType, retReg);
            for (auto inst : convInsts)
            {
                insert(inst);
            }
            retReg = getMaxReg();
        }
        
        insert(createRetInst(funcRetType, retReg));
        Block* unreachableBlock = createBlock();
        enterBlock(unreachableBlock);
    }

    void ASTCodeGen::visit(FE::AST::WhileStmt& node, Module* m)
    {
        // 保存原循环标签
        size_t oldLoopStart = curFunc->loopStartLabel;
        size_t oldLoopEnd   = curFunc->loopEndLabel;

        // 创建基本块
        Block* condBlock = createBlock();
        Block* bodyBlock = createBlock();
        Block* endBlock  = createBlock();

        size_t condLabel = condBlock->blockId;
        size_t bodyLabel = bodyBlock->blockId;
        size_t endLabel  = endBlock->blockId;

        // 更新循环标签
        curFunc->loopStartLabel = condLabel;
        curFunc->loopEndLabel   = endLabel;

        // 跳转到条件块
        if (curBlock->insts.empty() || !curBlock->insts.back()->isTerminator())
            insert(createBranchInst(condLabel));
        exitBlock();

        // 条件块
        enterBlock(condBlock);
        if (node.cond) {
            //条件如果是左值的话，要当成右值处理！
            auto lvalExpr = dynamic_cast<FE::AST::LeftValExpr*>(node.cond);
            if(lvalExpr) lvalExpr->isLval = false;

            apply(*this, *node.cond, m);
            
            Operand* bodyOp = getLabelOperand(bodyLabel);
            Operand* endOp  = getLabelOperand(endLabel);

            // 如果有短路求值列表,回填它们
            if (!node.cond->true_list.empty() || !node.cond->false_list.empty()) {
                backpatch(node.cond->true_list, bodyOp, nullptr);
                backpatch(node.cond->false_list, nullptr, endOp);
            } 
            else {
                size_t condReg = getMaxReg();
                DataType condType = convert(node.cond->attr.val.value.type);
                
                if (condType != DataType::I1) {
                    auto convInsts = createTypeConvertInst(condType, DataType::I1, condReg);
                    for (auto inst : convInsts) insert(inst);
                    condReg = getMaxReg();
                }
                insert(createBranchInst(condReg, bodyLabel, endLabel));
            }
        } else {
            insert(createBranchInst(bodyLabel));
        }
        exitBlock();

        // 循环体块
        enterBlock(bodyBlock);
        if (node.body)
            apply(*this, *node.body, m);
        if (curBlock->insts.empty() || !curBlock->insts.back()->isTerminator())
            insert(createBranchInst(condLabel));
        exitBlock();

        // 结束块
        enterBlock(endBlock);

        // 恢复原循环标签
        curFunc->loopStartLabel = oldLoopStart;
        curFunc->loopEndLabel   = oldLoopEnd;
        
    }

    void ASTCodeGen::visit(FE::AST::IfStmt& node, Module* m)
    {
        // 创建新的基本块（使用 createBlock 自动管理 ID）
        Block* thenBlock = createBlock();
        Block* elseBlock = node.elseStmt ? createBlock() : nullptr;
        Block* endBlock = createBlock();
        
        size_t thenLabel = thenBlock->blockId;
        size_t elseLabel = elseBlock ? elseBlock->blockId : endBlock->blockId;
        size_t endLabel = endBlock->blockId;

        // 生成条件表达式
        if (node.cond)
        {
            //条件如果是左值的话，要当成右值处理！
            auto lvalExpr = dynamic_cast<FE::AST::LeftValExpr*>(node.cond);
            if(lvalExpr) lvalExpr->isLval = false;

            apply(*this, *node.cond, m);
            
            Operand* thenOp = getLabelOperand(thenLabel);
            Operand* elseOp = getLabelOperand(elseLabel);
            
            // 检查是否有短路求值列表
            if (!node.cond->true_list.empty() || !node.cond->false_list.empty())
            {
                backpatch(node.cond->true_list, thenOp, nullptr);
                backpatch(node.cond->false_list, nullptr, elseOp);
            }
            else
            {
                // 常规条件表达式
                size_t condReg = getMaxReg();
                DataType condType = convert(node.cond->attr.val.value.type);
                
                if (condType != DataType::I1)
                {
                    auto convInsts = createTypeConvertInst(condType, DataType::I1, condReg);
                    for (auto inst : convInsts) insert(inst);
                    condReg = getMaxReg();
                }
                
                insert(createBranchInst(condReg, thenLabel, elseLabel));
            }
        }
        
        exitBlock();
        
        // then 分支
        enterBlock(thenBlock);
        if (node.thenStmt)
        {
            apply(*this, *node.thenStmt, m);
        }
        if (curBlock->insts.empty() || !curBlock->insts.back()->isTerminator())
        {
            insert(createBranchInst(endLabel));
        }
        exitBlock();
        
        // else 分支
        if (node.elseStmt)
        {
            enterBlock(elseBlock);
            apply(*this, *node.elseStmt, m);
            if (curBlock->insts.empty() || !curBlock->insts.back()->isTerminator())
            {
                insert(createBranchInst(endLabel));
            }
            exitBlock();
        }
        
        // 结束块
        enterBlock(endBlock);
    }

    void ASTCodeGen::visit(FE::AST::BreakStmt& node, Module* m)
    {
        // TODO(Lab 3-2): 生成 break 的无条件跳转至循环结束块
        (void)node;
        (void)m;
        // TODO("Lab3-2: Implement BreakStmt IR generation");
    
        insert(createBranchInst(curFunc->loopEndLabel));
        Block* unreachableBlock = createBlock();
        enterBlock(unreachableBlock);
    }

    void ASTCodeGen::visit(FE::AST::ContinueStmt& node, Module* m)
    {
        // TODO(Lab 3-2): 生成 continue 的无条件跳转至循环步进/条件块
        (void)node;
        (void)m;
        // TODO("Lab3-2: Implement ContinueStmt IR generation");
    
        insert(createBranchInst(curFunc->loopStartLabel));
        Block* unreachableBlock = createBlock();
        enterBlock(unreachableBlock);
    }

    void ASTCodeGen::visit(FE::AST::ForStmt& node, Module* m)
    {
        // TODO(Lab 3-2): 生成 for 循环 IR（init/cond/body/step 基本块与循环标签）
        // (void)node;
        // (void)m;
        // TODO("Lab3-2: Implement ForStmt IR generation");

        // 初始化
        if (node.init)
        {
            apply(*this, *node.init, m);
        }
        
        // 创建基本块
        Block* condBlock = createBlock();
        Block* bodyBlock = createBlock();
        Block* stepBlock = createBlock();
        Block* endBlock = createBlock();
        
        size_t condLabel = condBlock->blockId;
        size_t bodyLabel = bodyBlock->blockId;
        size_t stepLabel = stepBlock->blockId;
        size_t endLabel = endBlock->blockId;

        size_t oldLoopStart = curFunc->loopStartLabel;
        size_t oldLoopEnd = curFunc->loopEndLabel;
        curFunc->loopStartLabel = stepLabel;
        curFunc->loopEndLabel = endLabel;
        
        if (curBlock->insts.empty() || !curBlock->insts.back()->isTerminator())
            insert(createBranchInst(condLabel));
        exitBlock();
        
        // 条件块
        enterBlock(condBlock);
        if (node.cond)
        {
            apply(*this, *node.cond, m);
            size_t condReg = getMaxReg();
            
            DataType condType = convert(node.cond->attr.val.value.type);
            if (condType != DataType::I1)
            {
                auto convInsts = createTypeConvertInst(condType, DataType::I1, condReg);
                for (auto inst : convInsts) insert(inst);
                condReg = getMaxReg();
            }
            
            insert(createBranchInst(condReg, bodyLabel, endLabel));
        }
        else
        {
            insert(createBranchInst(bodyLabel));
        }
        exitBlock();
        
        // 循环体
        enterBlock(bodyBlock);
        if (node.body)
        {
            apply(*this, *node.body, m);
        }
        if (curBlock->insts.empty() || !curBlock->insts.back()->isTerminator())
        {
            insert(createBranchInst(stepLabel));
        }
        exitBlock();
        
        // 步进
        enterBlock(stepBlock);
        if (node.step)
        {
            apply(*this, *node.step, m);
        }
        insert(createBranchInst(condLabel));
        exitBlock();
        
        // 结束块
        enterBlock(endBlock);
        
        curFunc->loopStartLabel = oldLoopStart;
        curFunc->loopEndLabel = oldLoopEnd;  
    }
}  // namespace ME
