#include <middleend/visitor/codegen/ast_codegen.h>
#include <debug.h>
#include <iostream>
#include <functional>

namespace ME
{
    void ASTCodeGen::visit(FE::AST::Initializer& node, Module* m)
    {
        (void)m;
        ERROR("Initializer should not appear here, at line %d", node.line_num);
    }
    void ASTCodeGen::visit(FE::AST::InitializerList& node, Module* m)
    {
        (void)m;
        ERROR("InitializerList should not appear here, at line %d", node.line_num);
    }
    void ASTCodeGen::visit(FE::AST::VarDeclarator& node, Module* m)
    {
        (void)m;
        ERROR("VarDeclarator should not appear here, at line %d", node.line_num);
    }
    void ASTCodeGen::visit(FE::AST::ParamDeclarator& node, Module* m)
    {
        (void)m;
        ERROR("ParamDeclarator should not appear here, at line %d", node.line_num);
    }

    void ASTCodeGen::emitArrayInit(DataType elemType, Operand* basePtr, const std::vector<int>& dims,
        FE::AST::InitializerList* initList, int depth, int& linearIndex, Module* m)
    {
        // 辅助函数：线性索引转多维坐标
        auto linearToCoord = [&](size_t linear) -> std::vector<int> {
            std::vector<int> res(dims.size(), 0);
            size_t val = linear;
            for (int k = static_cast<int>(dims.size()) - 1; k >= 0; --k)
            {
                res[k] = val % dims[k];
                val /= dims[k];
            }
            return res;
        };

        // 辅助函数：计算从指定维度到末尾的子对象大小
        auto sizeFrom = [&](size_t d) -> size_t {
            size_t sz = 1;
            for (size_t i = d; i < dims.size(); ++i)
                sz *= static_cast<size_t>(dims[i]);
            return sz;
        };

        // 辅助函数：生成一个元素的 store 指令
        auto emitStore = [&](size_t pos, FE::AST::Initializer* initializer) {
            std::vector<int> coord = linearToCoord(pos);
            
            if (initializer && initializer->init_val)
            {
                if (auto lv = dynamic_cast<FE::AST::LeftValExpr*>(initializer->init_val))
                {
                    lv->isLval = false;
                }
                apply(*this, *initializer->init_val, m);
                size_t valReg = getMaxReg();

                std::vector<Operand*> gepIndices;
                gepIndices.push_back(getImmeI32Operand(0));
                for (int idx : coord) gepIndices.push_back(getImmeI32Operand(idx));

                size_t gepReg = getNewRegId();
                auto   gep    = createGEP_I32Inst(elemType, basePtr, dims, gepIndices, gepReg);
                insert(gep);

                DataType initType = convert(initializer->init_val->attr.val.value.type);
                if (initType != elemType)
                {
                    auto convInsts = createTypeConvertInst(initType, elemType, valReg);
                    for (auto inst : convInsts) insert(inst);
                    valReg = getMaxReg();
                }

                auto storeInst = createStoreInst(elemType, getRegOperand(valReg), getRegOperand(gepReg));
                insert(storeInst);
            }
        };

        size_t totalElems = sizeFrom(0);
        size_t currentPos = static_cast<size_t>(linearIndex);

        // 递归填充函数（与全局数组逻辑一致）
        std::function<void(FE::AST::DeclNode*, size_t)> fill;
        fill = [&](FE::AST::DeclNode* node, size_t d) {
            if (currentPos >= totalElems) return;

            // 标量层：直接生成 store
            if (d == dims.size())
            {
                // 展开嵌套列表，只取第一个元素
                if (auto* lst = dynamic_cast<FE::AST::InitializerList*>(node))
                {
                    if (lst->init_list && lst->init_list->size() > 1)
                    {
                        std::cerr << "Warning: excess elements in scalar initializer for local array, "
                                  << "only first element will be used" << std::endl;
                    }
                    if (lst->init_list && !lst->init_list->empty())
                    {
                        fill(lst->init_list->front(), d);
                        return;
                    }
                }
                
                auto* init = dynamic_cast<FE::AST::Initializer*>(node);
                emitStore(currentPos, init);
                ++currentPos;
                return;
            }

            // 列表层：混合模式处理
            if (auto* list = dynamic_cast<FE::AST::InitializerList*>(node))
            {
                // 空列表：跳过当前子对象
                if (!list->init_list || list->init_list->empty())
                {
                    size_t subSize = sizeFrom(d + 1);
                    currentPos += subSize;
                    return;
                }
                
                for (auto* sub : *(list->init_list))
                {
                    if (currentPos >= totalElems) break;

                    if (auto* init = dynamic_cast<FE::AST::Initializer*>(sub))
                    {
                        // 标量：线性填充
                        fill(init, dims.size());
                    }
                    else if (auto* subList = dynamic_cast<FE::AST::InitializerList*>(sub))
                    {
                        // 列表：判断是否在子对象边界
                        bool foundBoundary = false;
                        size_t targetDepth = d + 1;
                        
                        for (size_t dd = d + 1; dd < dims.size(); ++dd)
                        {
                            size_t subSize = sizeFrom(dd);
                            if (currentPos % subSize == 0)
                            {
                                targetDepth = dd;
                                foundBoundary = true;
                                break;
                            }
                        }
                        
                        if (foundBoundary)
                        {
                            // 在子对象边界：填充该层子对象
                            size_t subSize = sizeFrom(targetDepth);
                            size_t before = currentPos;
                            fill(subList, targetDepth);
                            size_t produced = currentPos - before;
                            
                            // 超出容量：警告并回退
                            if (produced > subSize)
                            {
                                std::cerr << "Warning: excess elements in array initializer for local array, "
                                          << (produced - subSize) << " element(s) will be discarded" << std::endl;
                                currentPos = before + subSize;
                            }
                        else if (produced < subSize)
                        {
                            // 补齐到当前子对象末尾（已由 memset 置 0）
                            currentPos = before + subSize;
                        }
                        }
                        else
                        {
                            // 不在边界：只取第一个元素
                            fill(subList, dims.size());
                        }
                    }
                }
            }
        };

        fill(initList, static_cast<size_t>(depth));
        linearIndex = static_cast<int>(currentPos);
    }

    void ASTCodeGen::visit(FE::AST::VarDeclaration& node, Module* m)
    {
        // TODO(Lab 3-2): 生成变量声明 IR（alloca、数组零初始化、可选初始化表达式）
        // (void)node;
        // (void)m;
        // TODO("Lab3-2: Implement VarDeclaration IR generation");
    
        if (!node.decls) return;
        
        DataType dt = convert(node.type);
        
        for (auto varDecl : *(node.decls))
        {
            auto lval = dynamic_cast<FE::AST::LeftValExpr*>(varDecl->lval);
            if (!lval || !lval->entry) continue;
            
            size_t ptrReg = getNewRegId();
            
            bool isArray = (lval->indices && !lval->indices->empty());
            
            if (isArray)
            {
                std::vector<int> dims;
                for (auto idx : *(lval->indices))
                {
                    if (idx->attr.val.isConstexpr)
                    {
                        dims.push_back(idx->attr.val.getInt());
                    }
                }
                FE::AST::VarAttr attr(node.type, node.isConstDecl);
                attr.arrayDims = dims;
                
                if (curFunc && !curFunc->blocks.empty())
                {
                    auto allocaInst = createAllocaInst(dt, ptrReg, dims);
                    queueEntryAlloca(allocaInst);
                }
                else
                {
                    auto allocaInst = createAllocaInst(dt, ptrReg, dims);
                    insert(allocaInst);
                }
                
                name2reg.addSymbol(lval->entry, ptrReg);
                reg2attr[ptrReg] = attr;
                
                int totalSize = 1;
                for (int dim : dims) totalSize *= dim;
                int byteSize = totalSize * 4;
                
                CallInst::argList memsetArgs;
                memsetArgs.push_back({DataType::PTR, getRegOperand(ptrReg)});
                memsetArgs.push_back({DataType::I8, getImmeI32Operand(0)});
                memsetArgs.push_back({DataType::I32, getImmeI32Operand(byteSize)});
                memsetArgs.push_back({DataType::I1, getImmeI32Operand(0)});
                
                auto memsetCall = createCallInst(DataType::VOID, "llvm.memset.p0.i32", memsetArgs);
                insert(memsetCall);

                if (varDecl->init)
                {
                    auto initListNode = dynamic_cast<FE::AST::InitializerList*>(varDecl->init);
                    if (initListNode) {
                        int linearIndex = 0;
                        emitArrayInit(dt, getRegOperand(ptrReg), dims, initListNode, 0, linearIndex, m);
                    }
                }
            }
            else
            {
                FE::AST::VarAttr attr(node.type, node.isConstDecl);
                if (curFunc && !curFunc->blocks.empty())
                {
                    auto allocaInst = createAllocaInst(dt, ptrReg);
                    queueEntryAlloca(allocaInst);
                }
                else
                {
                    auto allocaInst = createAllocaInst(dt, ptrReg);
                    insert(allocaInst);
                }
                
                name2reg.addSymbol(lval->entry, ptrReg);
                reg2attr[ptrReg] = attr;
                
                if (varDecl->init && varDecl->init->singleInit)
                {
                    auto initializer = dynamic_cast<FE::AST::Initializer*>(varDecl->init);
                    if (initializer && initializer->init_val)
                    {
                        auto rhsLval = dynamic_cast<FE::AST::LeftValExpr*>(initializer->init_val);
                        if (rhsLval) rhsLval->isLval = false;

                        apply(*this, *initializer->init_val, m);
                        size_t valReg = getMaxReg();
                        
                        DataType valType = convert(initializer->init_val->attr.val.value.type);
                        if (valType != dt)
                        {
                            auto convInsts = createTypeConvertInst(valType, dt, valReg);
                            for (auto inst : convInsts) insert(inst);
                            valReg = getMaxReg();
                        }
                        
                        auto storeInst = createStoreInst(dt, getRegOperand(valReg), getRegOperand(ptrReg));
                        insert(storeInst);
                    }
                }
                else if (node.isConstDecl || !varDecl->init)
                {
                    if (dt == DataType::I32)
                    {
                        auto storeInst = createStoreInst(dt, getImmeI32Operand(0), getRegOperand(ptrReg));
                        insert(storeInst);
                    }
                    else if (dt == DataType::F32)
                    {
                        auto storeInst = createStoreInst(dt, getImmeF32Operand(0.0f), getRegOperand(ptrReg));
                        insert(storeInst);
                    }
                }
            }
        }
    }
}  // namespace ME
