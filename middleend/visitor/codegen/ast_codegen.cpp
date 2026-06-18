#include <middleend/visitor/codegen/ast_codegen.h>
#include <debug.h>
#include <functional>
#include <numeric>
#include <iostream>

namespace ME
{
    void ASTCodeGen::queueEntryAlloca(Instruction* allocaInst)
    {
        if (!allocaInst) return;
        pendingEntryAllocas.push_back(allocaInst);
    }

    void ASTCodeGen::flushEntryAllocas()
    {
        if (pendingEntryAllocas.empty()) return;
        if (!curFunc || curFunc->blocks.empty()) return;

        Block* entryBlock = curFunc->blocks[0];

        // 将 entryBlock 的 insts 分为：已有 allocas 前缀 + 其余指令
        auto it = entryBlock->insts.begin();
        while (it != entryBlock->insts.end() && (*it)->opcode == Operator::ALLOCA) ++it;

        std::deque<Instruction*> newInsts;
        // keep existing alloca prefix
        for (auto it2 = entryBlock->insts.begin(); it2 != it; ++it2) newInsts.push_back(*it2);
        // append pending allocas
        for (auto* a : pendingEntryAllocas) newInsts.push_back(a);
        // append rest
        for (auto it2 = it; it2 != entryBlock->insts.end(); ++it2) newInsts.push_back(*it2);

        entryBlock->insts = std::move(newInsts);
        pendingEntryAllocas.clear();
    }
    void ASTCodeGen::libFuncRegister(Module* m)
    {
        auto& decls = m->funcDecls;

        // int getint();
        decls.emplace_back(new FuncDeclInst(DataType::I32, "getint"));

        // int getch();
        decls.emplace_back(new FuncDeclInst(DataType::I32, "getch"));

        // int getarray(int a[]);
        decls.emplace_back(new FuncDeclInst(DataType::I32, "getarray", {DataType::PTR}));

        // float getfloat();
        decls.emplace_back(new FuncDeclInst(DataType::F32, "getfloat"));

        // int getfarray(float a[]);
        decls.emplace_back(new FuncDeclInst(DataType::I32, "getfarray", {DataType::PTR}));

        // void putint(int a);
        decls.emplace_back(new FuncDeclInst(DataType::VOID, "putint", {DataType::I32}));

        // void putch(int a);
        decls.emplace_back(new FuncDeclInst(DataType::VOID, "putch", {DataType::I32}));

        // void putarray(int n, int a[]);
        decls.emplace_back(new FuncDeclInst(DataType::VOID, "putarray", {DataType::I32, DataType::PTR}));

        // void putfloat(float a);
        decls.emplace_back(new FuncDeclInst(DataType::VOID, "putfloat", {DataType::F32}));

        // void putfarray(int n, float a[]);
        decls.emplace_back(new FuncDeclInst(DataType::VOID, "putfarray", {DataType::I32, DataType::PTR}));

        // void starttime(int lineno);
        decls.emplace_back(new FuncDeclInst(DataType::VOID, "_sysy_starttime", {DataType::I32}));

        // void stoptime(int lineno);
        decls.emplace_back(new FuncDeclInst(DataType::VOID, "_sysy_stoptime", {DataType::I32}));

        // llvm memset
        decls.emplace_back(new FuncDeclInst(
            DataType::VOID, "llvm.memset.p0.i32", {DataType::PTR, DataType::I8, DataType::I32, DataType::I1}));
    }

    void ASTCodeGen::handleGlobalVarDecl(FE::AST::VarDeclStmt* decls, Module* m)
    {
        auto decl = decls->decl;
        if (!decl || !decl->decls) return;

        DataType dt = convert(decl->type);
        
        for (auto varDecl : *(decl->decls))
        {
            auto lval = dynamic_cast<FE::AST::LeftValExpr*>(varDecl->lval);
            if (!lval || !lval->entry) continue;

            std::string name = lval->entry->getName();
            
            // 从符号表获取变量属性
            auto it = glbSymbols.find(lval->entry);
            if (it == glbSymbols.end()) continue;
            
            const FE::AST::VarAttr& varAttr = it->second;
            
            // 检查是否是数组
            bool isArray = !varAttr.arrayDims.empty();
            
            if (isArray)
            {
                // 全局数组声明：确保初始化列表被填充
                FE::AST::VarAttr attr = varAttr;  // 复制一份，便于补全initList

                // 根据元素类型生成默认值（0 或 0.0）
                auto makeZeroVal = [&](DataType t) -> FE::AST::VarValue
                {
                    switch (t)
                    {
                        case DataType::F32: return FE::AST::VarValue(0.0f);
                        default: return FE::AST::VarValue(0);
                    }
                };

                // 重新根据AST初始化器填充（覆盖语义阶段的 initList）
                if (varDecl->init)
                {
                    attr.initList.clear();

                    auto sizeFrom = [&](size_t depth) -> size_t
                    {
                        size_t sz = 1;
                        for (size_t i = depth; i < attr.arrayDims.size(); ++i)
                            sz *= static_cast<size_t>(attr.arrayDims[i]);
                        return sz;
                    };

                    size_t totalElems = sizeFrom(0);

                    // 递归填充，列表初始化标量时只取第一个元素，超出容量丢弃, 并且发出警告
                    std::function<size_t(FE::AST::DeclNode*, size_t)> fill;
                    fill = [&](FE::AST::DeclNode* node, size_t depth) -> size_t
                    {
                        if (attr.initList.size() >= totalElems) return 0;

                        // 标量层
                        if (depth == attr.arrayDims.size())
                        {
                            // 检查是否用列表初始化标量
                            if (auto* lst = dynamic_cast<FE::AST::InitializerList*>(node))
                            {
                                if (lst->init_list && lst->init_list->size() > 1)
                                {
                                    std::cerr << "Warning: excess elements in scalar initializer for global array '"
                                              << name << "', only first element will be used" << std::endl;
                                }
                            }
                            
                            // 展开任何嵌套列表，取第一个可用元素
                            auto unwrapToScalar = [](FE::AST::DeclNode* n, auto& ref) -> FE::AST::DeclNode* {
                                if (auto* lst = dynamic_cast<FE::AST::InitializerList*>(n))
                                {
                                    if (lst->init_list && !lst->init_list->empty())
                                        return ref(lst->init_list->front(), ref);
                                }
                                return n;
                            };
                            FE::AST::DeclNode* scalar = unwrapToScalar(node, unwrapToScalar);
                            
                            auto* init = dynamic_cast<FE::AST::Initializer*>(scalar);
                            if (init && init->attr.val.isConstexpr)
                            {
                                if (dt == DataType::F32)
                                    attr.initList.emplace_back(init->attr.val.getFloat());
                                else
                                    attr.initList.emplace_back(init->attr.val.getInt());
                            }
                            else
                            {
                                attr.initList.emplace_back(makeZeroVal(dt));
                            }
                            return 1;
                        }

                        auto padZeros = [&](size_t n)
                        {
                            size_t remainCap = (totalElems > attr.initList.size())
                                                   ? totalElems - attr.initList.size()
                                                   : 0;
                            size_t toAdd = std::min(n, remainCap);
                            for (size_t i = 0; i < toAdd; ++i) attr.initList.emplace_back(makeZeroVal(dt));
                        };

                        if (auto* list = dynamic_cast<FE::AST::InitializerList*>(node))
                        {
                            // 空列表 {} ：填充 0 到当前子对象结束
                            if (!list->init_list || list->init_list->empty())
                            {
                                size_t subSize = sizeFrom(depth + 1);
                                padZeros(subSize);
                                return subSize;
                            }
                            
                            // 混合模式：标量线性填充，列表按当前位置容量处理
                            for (auto* sub : *(list->init_list))
                                {
                                    if (attr.initList.size() >= totalElems) break;

                                    if (auto* init = dynamic_cast<FE::AST::Initializer*>(sub))
                                    {
                                        // 标量：直接线性填充
                                        fill(init, attr.arrayDims.size());
                                    }
                                    else if (auto* subList = dynamic_cast<FE::AST::InitializerList*>(sub))
                                    {
                                        // 列表：判断应该填充哪一层的子对象
                                        size_t currentPos = attr.initList.size();
                                        
                                        // 从内到外检查各层子对象边界
                                        bool foundBoundary = false;
                                        size_t targetDepth = depth + 1;
                                        
                                        for (size_t d = depth + 1; d < attr.arrayDims.size(); ++d)
                                        {
                                            size_t subSize = 1;
                                            for (size_t i = d; i < attr.arrayDims.size(); ++i)
                                                subSize *= static_cast<size_t>(attr.arrayDims[i]);
                                            
                                            if (currentPos % subSize == 0)
                                            {
                                                targetDepth = d;
                                                foundBoundary = true;
                                                break;
                                            }
                                        }
                                        
                                        if (foundBoundary)
                                        {
                                            // 在某层子对象边界：填充该层子对象
                                            size_t subSize = sizeFrom(targetDepth);
                                            size_t before = attr.initList.size();
                                            fill(subList, targetDepth);
                                            size_t produced = attr.initList.size() - before;
                                            
                                            // 限制在子对象容量内，超出部分丢弃
                                            if (produced > subSize)
                                            {
                                                std::cerr << "Warning: excess elements in array initializer for global array '"
                                                          << name << "', " << (produced - subSize) 
                                                          << " element(s) will be discarded" << std::endl;
                                                attr.initList.resize(before + subSize);
                                            }
                                            else if (produced < subSize)
                                                padZeros(subSize - produced);
                                        }
                                        else
                                        {
                                            // 不在任何子对象边界：只取第一个元素线性填充
                                            fill(subList, attr.arrayDims.size());
                                        }
                                    }
                                }
                        }
                        
                        return 0;
                    };

                    fill(varDecl->init, 0);
                }

                // 计算数组总元素个数，用于补零或截断
                size_t totalElems = 1;
                for (int dim : attr.arrayDims) totalElems *= static_cast<size_t>(dim);

                if (attr.initList.size() > totalElems)
                {
                    attr.initList.resize(totalElems);
                }
                else
                {
                    while (attr.initList.size() < totalElems)
                    {
                        attr.initList.push_back(makeZeroVal(dt));
                    }
                }

                auto glbDecl = new GlbVarDeclInst(dt, name, attr);
                m->globalVars.push_back(glbDecl);
            }
            else
            {
                // 标量变量
                Operand* initVal = nullptr;
                
                // 优先从 VarAttr 的 initList 获取初始值
                if (!varAttr.initList.empty())
                {
                    const FE::AST::VarValue& val = varAttr.initList[0];
                    if (dt == DataType::I32)
                    {
                        initVal = getImmeI32Operand(val.getInt());  // use typed getter to avoid bit reinterpretation
                    }
                    else if (dt == DataType::F32)
                    {
                        initVal = getImmeF32Operand(val.getFloat());
                    }
                }
                // 如果initList为空，尝试从AST节点获取
                else if (varDecl->init && varDecl->init->singleInit)
                {
                    auto initializer = dynamic_cast<FE::AST::Initializer*>(varDecl->init);
                    if (initializer)
                    {
                        // 检查initializer本身是否是常量
                        if (initializer->attr.val.isConstexpr)
                        {
                            if (dt == DataType::I32)
                            {
                                initVal = getImmeI32Operand(initializer->attr.val.getInt());
                            }
                            else if (dt == DataType::F32)
                            {
                                initVal = getImmeF32Operand(initializer->attr.val.getFloat());
                            }
                        }
                        // 检查初始化表达式
                        else if (initializer->init_val && initializer->init_val->attr.val.isConstexpr)
                        {
                            if (dt == DataType::I32)
                            {
                                initVal = getImmeI32Operand(initializer->init_val->attr.val.getInt());
                            }
                            else if (dt == DataType::F32)
                            {
                                initVal = getImmeF32Operand(initializer->init_val->attr.val.getFloat());
                            }
                        }
                    }
                }
                
                // 默认初始化为 0
                if (!initVal)
                {
                    if (dt == DataType::I32)
                    {
                        initVal = getImmeI32Operand(0);
                    }
                    else if (dt == DataType::F32)
                    {
                        initVal = getImmeF32Operand(0.0f);
                    }
                }

                auto glbDecl = new GlbVarDeclInst(dt, name, initVal);
                m->globalVars.push_back(glbDecl);
            }
        }
    }

    void ASTCodeGen::visit(FE::AST::Root& node, Module* m)
    {
        // 示例：注册库函数
        libFuncRegister(m);

        // TODO(Lab 3-2): 生成模块级 IR
        // 处理顶层语句：全局变量声明、函数定义等
        // (void)node;
        // (void)m;
        // TODO("Lab3-2: Implement Root IR generation");
        
        // 处理顶层语句
        auto stmts = node.getStmts();
        if (!stmts) return;

        for (auto stmt : *stmts)
        {
            if (stmt->isVarDeclStmt())
            {
                // 全局变量声明
                auto varDeclStmt = dynamic_cast<FE::AST::VarDeclStmt*>(stmt);
                if (varDeclStmt)
                {
                    handleGlobalVarDecl(varDeclStmt, m);
                }
            }
            else
            {
                // 函数定义
                apply(*this, *stmt, m);
            }
        }
    }

    LoadInst* ASTCodeGen::createLoadInst(DataType t, Operand* ptr, size_t resReg)
    {
        return new LoadInst(t, ptr, getRegOperand(resReg));
    }

    StoreInst* ASTCodeGen::createStoreInst(DataType t, size_t valReg, Operand* ptr)
    {
        return new StoreInst(t, getRegOperand(valReg), ptr);
    }
    StoreInst* ASTCodeGen::createStoreInst(DataType t, Operand* val, Operand* ptr)
    {
        return new StoreInst(t, val, ptr);
    }

    ArithmeticInst* ASTCodeGen::createArithmeticI32Inst(Operator op, size_t lhsReg, size_t rhsReg, size_t resReg)
    {
        return new ArithmeticInst(
            op, DataType::I32, getRegOperand(lhsReg), getRegOperand(rhsReg), getRegOperand(resReg));
    }
    ArithmeticInst* ASTCodeGen::createArithmeticI32Inst_ImmeLeft(Operator op, int lhsVal, size_t rhsReg, size_t resReg)
    {
        return new ArithmeticInst(
            op, DataType::I32, getImmeI32Operand(lhsVal), getRegOperand(rhsReg), getRegOperand(resReg));
    }
    ArithmeticInst* ASTCodeGen::createArithmeticI32Inst_ImmeAll(Operator op, int lhsVal, int rhsVal, size_t resReg)
    {
        return new ArithmeticInst(
            op, DataType::I32, getImmeI32Operand(lhsVal), getImmeI32Operand(rhsVal), getRegOperand(resReg));
    }
    ArithmeticInst* ASTCodeGen::createArithmeticF32Inst(Operator op, size_t lhsReg, size_t rhsReg, size_t resReg)
    {
        return new ArithmeticInst(
            op, DataType::F32, getRegOperand(lhsReg), getRegOperand(rhsReg), getRegOperand(resReg));
    }
    ArithmeticInst* ASTCodeGen::createArithmeticF32Inst_ImmeLeft(
        Operator op, float lhsVal, size_t rhsReg, size_t resReg)
    {
        return new ArithmeticInst(
            op, DataType::F32, getImmeF32Operand(lhsVal), getRegOperand(rhsReg), getRegOperand(resReg));
    }
    ArithmeticInst* ASTCodeGen::createArithmeticF32Inst_ImmeAll(Operator op, float lhsVal, float rhsVal, size_t resReg)
    {
        return new ArithmeticInst(
            op, DataType::F32, getImmeF32Operand(lhsVal), getImmeF32Operand(rhsVal), getRegOperand(resReg));
    }

    IcmpInst* ASTCodeGen::createIcmpInst(ICmpOp cond, size_t lhsReg, size_t rhsReg, size_t resReg)
    {
        return new IcmpInst(DataType::I32, cond, getRegOperand(lhsReg), getRegOperand(rhsReg), getRegOperand(resReg));
    }
    IcmpInst* ASTCodeGen::createIcmpInst_ImmeRight(ICmpOp cond, size_t lhsReg, int rhsVal, size_t resReg)
    {
        return new IcmpInst(
            DataType::I32, cond, getRegOperand(lhsReg), getImmeI32Operand(rhsVal), getRegOperand(resReg));
    }
    FcmpInst* ASTCodeGen::createFcmpInst(FCmpOp cond, size_t lhsReg, size_t rhsReg, size_t resReg)
    {
        return new FcmpInst(DataType::F32, cond, getRegOperand(lhsReg), getRegOperand(rhsReg), getRegOperand(resReg));
    }
    FcmpInst* ASTCodeGen::createFcmpInst_ImmeRight(FCmpOp cond, size_t lhsReg, float rhsVal, size_t resReg)
    {
        return new FcmpInst(
            DataType::F32, cond, getRegOperand(lhsReg), getImmeF32Operand(rhsVal), getRegOperand(resReg));
    }

    FP2SIInst* ASTCodeGen::createFP2SIInst(size_t srcReg, size_t destReg)
    {
        return new FP2SIInst(getRegOperand(srcReg), getRegOperand(destReg));
    }
    SI2FPInst* ASTCodeGen::createSI2FPInst(size_t srcReg, size_t destReg)
    {
        return new SI2FPInst(getRegOperand(srcReg), getRegOperand(destReg));
    }
    ZextInst* ASTCodeGen::createZextInst(size_t srcReg, size_t destReg, size_t srcBits, size_t destBits)
    {
        ASSERT(srcBits == 1 && destBits == 32 && "Currently only support i1 to i32 zext");
        return new ZextInst(DataType::I1, DataType::I32, getRegOperand(srcReg), getRegOperand(destReg));
    }

    GEPInst* ASTCodeGen::createGEP_I32Inst(
        DataType t, Operand* ptr, std::vector<int> dims, std::vector<Operand*> is, size_t resReg)
    {
        return new GEPInst(t, DataType::I32, ptr, getRegOperand(resReg), dims, is);
    }

    CallInst* ASTCodeGen::createCallInst(DataType t, std::string funcName, CallInst::argList args, size_t resReg)
    {
        return new CallInst(t, funcName, args, getRegOperand(resReg));
    }
    CallInst* ASTCodeGen::createCallInst(DataType t, std::string funcName, CallInst::argList args)
    {
        return new CallInst(t, funcName, args);
    }
    CallInst* ASTCodeGen::createCallInst(DataType t, std::string funcName, size_t resReg)
    {
        return new CallInst(t, funcName, getRegOperand(resReg));
    }
    CallInst* ASTCodeGen::createCallInst(DataType t, std::string funcName) { return new CallInst(t, funcName); }

    RetInst* ASTCodeGen::createRetInst() { return new RetInst(DataType::VOID); }
    RetInst* ASTCodeGen::createRetInst(DataType t, size_t retReg) { return new RetInst(t, getRegOperand(retReg)); }
    RetInst* ASTCodeGen::createRetInst(int val) { return new RetInst(DataType::I32, getImmeI32Operand(val)); }
    RetInst* ASTCodeGen::createRetInst(float val) { return new RetInst(DataType::F32, getImmeF32Operand(val)); }

    BrCondInst* ASTCodeGen::createBranchInst(size_t condReg, size_t trueTar, size_t falseTar)
    {
        return new BrCondInst(getRegOperand(condReg), getLabelOperand(trueTar), getLabelOperand(falseTar));
    }
    BrUncondInst* ASTCodeGen::createBranchInst(size_t tar) { return new BrUncondInst(getLabelOperand(tar)); }

    AllocaInst* ASTCodeGen::createAllocaInst(DataType t, size_t ptrReg)
    {
        return new AllocaInst(t, getRegOperand(ptrReg));
    }
    AllocaInst* ASTCodeGen::createAllocaInst(DataType t, size_t ptrReg, std::vector<int> dims)
    {
        return new AllocaInst(t, getRegOperand(ptrReg), dims);
    }

    std::list<Instruction*> ASTCodeGen::createTypeConvertInst(DataType from, DataType to, size_t srcReg)
    {
        if (from == to) return {};
        auto isSupported = [](DataType dt) {
            return dt == DataType::I1 || dt == DataType::I32 || dt == DataType::F32;
        };
        // 对暂不支持的类型转换直接返回空列表，避免无意义的断言崩溃。
        if (!isSupported(from) || !isSupported(to)) return {};

        std::list<Instruction*> insts;

        switch (from)
        {
            case DataType::I1:
            {
                switch (to)
                {
                    case DataType::I32:
                    {
                        size_t    destReg = getNewRegId();
                        ZextInst* zext    = createZextInst(srcReg, destReg, 1, 32);
                        insts.push_back(zext);
                        break;
                    }
                    case DataType::F32:
                    {
                        size_t    i32Reg = getNewRegId();
                        ZextInst* zext   = createZextInst(srcReg, i32Reg, 1, 32);
                        insts.push_back(zext);
                        size_t f32Reg = getNewRegId();
                        insts.push_back(createSI2FPInst(i32Reg, f32Reg));
                        break;
                    }
                    default: ERROR("Type conversion not supported");
                }
                break;
            }
            case DataType::I32:
            {
                switch (to)
                {
                    case DataType::I1:
                    {
                        size_t    destReg = getNewRegId();
                        IcmpInst* icmp    = createIcmpInst_ImmeRight(ICmpOp::NE, srcReg, 0, destReg);
                        insts.push_back(icmp);
                        break;
                    }
                    case DataType::F32:
                    {
                        size_t destReg = getNewRegId();
                        insts.push_back(createSI2FPInst(srcReg, destReg));
                        break;
                    }
                    default: ERROR("Type conversion not supported");
                }
                break;
            }
            case DataType::F32:
            {
                switch (to)
                {
                    case DataType::I1:
                    {
                        size_t    destReg = getNewRegId();
                        FcmpInst* fcmp    = createFcmpInst_ImmeRight(FCmpOp::ONE, srcReg, 0.0f, destReg);
                        insts.push_back(fcmp);
                        break;
                    }
                    case DataType::I32:
                    {
                        size_t destReg = getNewRegId();
                        insts.push_back(createFP2SIInst(srcReg, destReg));
                        break;
                    }
                    default: ERROR("Type conversion not supported");
                }
                break;
            }
            default: ERROR("Type conversion not supported");
        }

        return insts;
    }
}  // namespace ME
