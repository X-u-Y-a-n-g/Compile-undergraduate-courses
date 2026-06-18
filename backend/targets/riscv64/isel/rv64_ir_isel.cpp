#include <backend/targets/riscv64/isel/rv64_ir_isel.h>
#include <backend/targets/riscv64/rv64_defs.h>
#include <backend/mir/m_instruction.h>
#include <middleend/module/ir_operand.h>
#include <map>
#include <string>
#include <algorithm>
#include <vector>
#include <cstring>

namespace BE::RV64
{
    namespace
    {
        // 简单上下文：记录函数内的虚拟寄存器映射与 alloca 信息
        struct FunctionContext
        {
            BE::Function*              mfunc = nullptr;
            std::map<size_t, Register> vregMap;   // IR reg id -> BE vreg
            std::map<size_t, int>      allocaId;  // 仅标记哪些 reg 是 alloca 结果（id -> ir reg id）
            std::map<size_t, BE::Block*> blockMap;
            BE::Block*                 curBlock = nullptr;

            void reset()
            {
                mfunc     = nullptr;
                vregMap   = {};
                allocaId  = {};
                blockMap  = {};
                curBlock  = nullptr;
            }
        } g_ctx;

        inline BE::DataType* asBEType(ME::DataType t)
        {
            switch (t)
            {
                case ME::DataType::I32: return BE::I32;
                case ME::DataType::I64: return BE::I64;
                case ME::DataType::F32: return BE::F32;
                case ME::DataType::DOUBLE: return BE::F64;
                case ME::DataType::PTR: return BE::PTR;
                case ME::DataType::I1:
                case ME::DataType::I8: return BE::I32;
                default: return BE::I64;
            }
        }

        inline int typeSizeBytes(ME::DataType t)
        {
            switch (t)
            {
                case ME::DataType::I32:
                case ME::DataType::F32: return 4;
                case ME::DataType::I1:
                case ME::DataType::I8: return 4;
                case ME::DataType::I64:
                case ME::DataType::DOUBLE:
                case ME::DataType::PTR: return 8;
                default: return 8;
            }
        }

        Register getOrCreateVReg(size_t irId, BE::DataType* dt)
        {
            auto it = g_ctx.vregMap.find(irId);
            if (it != g_ctx.vregMap.end()) return it->second;
            Register v = getVReg(dt);
            g_ctx.vregMap[irId] = v;
            return v;
        }

        Register materializeOperand(ME::Operand* op, BE::DataType* asType, BE::Block* block)
        {
            using OT = ME::OperandType;
            switch (op->getType())
            {
                case OT::REG: return getOrCreateVReg(op->getRegNum(), asType ? asType : BE::I64);
                case OT::IMMEI32:
                case OT::IMMEI64:
                {
                    Register dst = getVReg(asType ? asType : BE::I64);
                    int      val = static_cast<int>(static_cast<ME::ImmeI32Operand*>(op)->value);
                    block->insts.push_back(createMove(new RegOperand(dst), val));
                    return dst;
                }
                case OT::IMMEF32:
                {
                    Register dst = getVReg(asType ? asType : BE::F32);
                    float    val = static_cast<ME::ImmeF32Operand*>(op)->value;
                    block->insts.push_back(createMove(new RegOperand(dst), val));
                    return dst;
                }
                case OT::GLOBAL:
                {
                    auto* g   = static_cast<ME::GlobalOperand*>(op);
                    Register dst = getVReg(asType ? asType : BE::PTR);
                    Label   sym(g->name, false, true);
                    block->insts.push_back(createUInst(Operator::LA, dst, sym));
                    return dst;
                }
                default: break;
            }
            return getVReg(asType ? asType : BE::I64);
        }

        inline Operator pickLoadOp(BE::DataType* dt)
        {
            if (dt == BE::F32) return Operator::FLW;
            if (dt == BE::F64) return Operator::FLD;
            if (dt == BE::I32) return Operator::LW;
            return Operator::LD;
        }

        inline Operator pickStoreOp(BE::DataType* dt)
        {
            if (dt == BE::F32) return Operator::FSW;
            if (dt == BE::F64) return Operator::FSD;
            if (dt == BE::I32) return Operator::SW;
            return Operator::SD;
        }
    
        inline bool immFits12(int v) { return v >= -2048 && v <= 2047; }
    }  // namespace

    void IRIsel::runImpl() { apply(*this, *ir_module_); }

    void IRIsel::visit(ME::Module& module) { 
        // TODO("Handle rv64 ir isel for module"); }
        // 按函数逐个翻译
        // 先导入全局变量，保证后端能够输出 .data 段，避免链接期找不到符号
        for (auto* g : module.globalVars)
        {
            if (!g) continue;
            BE::DataType* dt = asBEType(g->dt);
            auto*         bg = new BE::GlobalVariable(dt, g->name);

            // 维度信息
            bg->dims = g->initList.arrayDims;

            auto pushInit = [&](int v) { bg->initVals.push_back(v); };

            if (g->init)
            {
                switch (g->init->getType())
                {
                    case ME::OperandType::IMMEI32:
                    case ME::OperandType::IMMEI64:
                    {
                        int val = static_cast<int>(static_cast<ME::ImmeI32Operand*>(g->init)->value);
                        pushInit(val);
                        break;
                    }
                    case ME::OperandType::IMMEF32:
                    {
                        float    f  = static_cast<ME::ImmeF32Operand*>(g->init)->value;
                        uint32_t bs = 0;
                        std::memcpy(&bs, &f, sizeof(float));
                        pushInit(static_cast<int>(bs));
                        break;
                    }
                    default: break;
                }
            }
            else if (!g->initList.initList.empty())
            {
                for (auto& v : g->initList.initList)
                {
                    if (dt == BE::F32)
                    {
                        float    f  = v.getFloat();
                        uint32_t bs = 0;
                        std::memcpy(&bs, &f, sizeof(float));
                        pushInit(static_cast<int>(bs));
                    }
                    else
                        pushInit(static_cast<int>(v.getInt()));
                }
            }

            m_backend_module->globals.push_back(bg);
        }

        for (auto* f : module.functions)
            if (f) apply(*this, *f);
    }

    void IRIsel::visit(ME::Function& func) { 
        // TODO("Handle rv64 ir isel for function"); }
        g_ctx.reset();
        std::string fname = func.funcDef ? func.funcDef->funcName : "func";
        g_ctx.mfunc       = new BE::Function(fname);
        m_backend_module->functions.push_back(g_ctx.mfunc);

        // 先创建 MIR 基本块骨架
        for (auto& [bid, irb] : func.blocks)
        {
            auto* mb = new BE::Block(static_cast<uint32_t>(bid));
            g_ctx.mfunc->blocks[bid] = mb;
            g_ctx.blockMap[bid]      = mb;
        }

        // 准备入口块与参数搬运/前言
        if (!func.blocks.empty())
        {
            uint32_t entryId = func.blocks.begin()->first;
            auto     it0     = g_ctx.blockMap.find(entryId);
            BE::Block* entry = (it0 != g_ctx.blockMap.end()) ? it0->second : nullptr;

            if (entry && func.funcDef)
            {
                std::vector<MInstruction*> prologue;

                std::vector<Register> intArgs = {PR::a0, PR::a1, PR::a2, PR::a3, PR::a4, PR::a5, PR::a6, PR::a7};
                std::vector<Register> fpArgs  = {PR::fa0, PR::fa1, PR::fa2, PR::fa3, PR::fa4, PR::fa5, PR::fa6, PR::fa7};
                int                   iInt    = 0;
                int                   iFp     = 0;
                int                   stackOffset = 0;

                // 栈上传参（超过寄存器部分），在调整sp之前完成
                for (auto& [argTy, argOp] : func.funcDef->argRegs)
                {
                    if (!argOp || argOp->getType() != ME::OperandType::REG) continue;
                    BE::DataType* dt   = asBEType(argTy);
                    bool          isFp = (dt == BE::F32 || dt == BE::F64);

                    bool needStack = false;
                    if (isFp)
                    {
                        if (iFp < static_cast<int>(fpArgs.size()))
                            ++iFp;
                        else
                            needStack = true;
                    }
                    else
                    {
                        if (iInt < static_cast<int>(intArgs.size()))
                            ++iInt;
                        else
                            needStack = true;
                    }

                    if (!needStack) continue;

                    Register vreg    = getOrCreateVReg(argOp->getRegNum(), dt);
                    int      sz      = typeSizeBytes(argTy);
                    int      aligned = ((sz + 7) / 8) * 8;
                    prologue.push_back(createIInst(pickLoadOp(dt), vreg, PR::sp, stackOffset));
                    stackOffset += aligned;
                }

                // 占位：调整 sp（stack size 后续由栈降低/寄存器分配修正）
                prologue.push_back(createIInst(Operator::ADDI, PR::sp, PR::sp, 0));
                // 保存 ra / s0
                prologue.push_back(createSInst(Operator::SD, PR::ra, PR::sp, 0));
                prologue.push_back(createSInst(Operator::SD, PR::fp, PR::sp, 8));
                // 设定 fp
                prologue.push_back(createIInst(Operator::ADDI, PR::fp, PR::sp, 0));

                // 参数搬运：物理寄存器 -> 虚拟寄存器
                iInt    = 0;
                iFp     = 0;

                for (auto& [argTy, argOp] : func.funcDef->argRegs)
                {
                    if (!argOp || argOp->getType() != ME::OperandType::REG) continue;
                    size_t       irId = argOp->getRegNum();
                    BE::DataType* dt  = asBEType(argTy);
                    Register     vreg = getOrCreateVReg(irId, dt);

                    Register src;
                    if (dt == BE::F32 || dt == BE::F64)
                    {
                        if (iFp < static_cast<int>(fpArgs.size())) src = fpArgs[iFp++];
                    }
                    else
                    {
                        if (iInt < static_cast<int>(intArgs.size())) src = intArgs[iInt++];
                    }

                    if (src.dt) prologue.push_back(createMove(new RegOperand(vreg), new RegOperand(src)));
                    // TODO: 超出寄存器的参数从栈加载
                }

                // 将前言插入入口块开头
                entry->insts.insert(entry->insts.begin(), prologue.begin(), prologue.end());
            }
        }

        // 遍历 IR 基本块
        for (auto& [bid, irb] : func.blocks)
        {
            g_ctx.curBlock = g_ctx.blockMap[bid];
            apply(*this, *irb);
        }

        // 计算局部对象偏移
        g_ctx.mfunc->frameInfo.calculateOffsets();
    }

    void IRIsel::visit(ME::Block& block) { 
        // TODO("Handle rv64 ir isel for block"); }
        for (auto* inst : block.insts)
            if (inst) apply(*this, *inst);
    }

    void IRIsel::visit(ME::LoadInst& inst) { 
        // TODO("Handle rv64 ir isel for load instruction"); }
        BE::DataType* dt   = asBEType(inst.dt);
        Register      dest = getOrCreateVReg(inst.res->getRegNum(), dt);

        auto emitLoad = [&](Register base, int offset) {
            g_ctx.curBlock->insts.push_back(createIInst(pickLoadOp(dt), dest, base, offset));
        };

        auto* ptrOp = inst.ptr;
        if (ptrOp->getType() == ME::OperandType::GLOBAL)
        {
            auto* g    = static_cast<ME::GlobalOperand*>(ptrOp);
            Register a = getVReg(BE::I64);
            Label    sym(g->name, false, true);
            g_ctx.curBlock->insts.push_back(createUInst(Operator::LA, a, sym));
            emitLoad(a, 0);
            return;
        }

        if (ptrOp->getType() == ME::OperandType::REG)
        {
            size_t rid = ptrOp->getRegNum();
            if (g_ctx.mfunc->frameInfo.hasObject(rid))
            {
                Register addr = getVReg(BE::I64);
                auto*    addi = createIInst(Operator::ADDI, addr, PR::sp, new FrameIndexOperand(static_cast<int>(rid)));
                addi->use_ops = true;
                g_ctx.curBlock->insts.push_back(addi);
                emitLoad(addr, 0);
                return;
            }
        }

        Register addrReg = materializeOperand(ptrOp, BE::PTR, g_ctx.curBlock);
        emitLoad(addrReg, 0);
    }

    void IRIsel::visit(ME::StoreInst& inst) { 
        // TODO("Handle rv64 ir isel for store instruction"); }
        BE::DataType* dt = asBEType(inst.dt);

        auto* ptrOp = inst.ptr;
        Register valReg = materializeOperand(inst.val, dt, g_ctx.curBlock);

        auto emitStore = [&](Register base, int offset) {
            g_ctx.curBlock->insts.push_back(createSInst(pickStoreOp(dt), valReg, base, offset));
        };

        if (ptrOp->getType() == ME::OperandType::GLOBAL)
        {
            auto* g    = static_cast<ME::GlobalOperand*>(ptrOp);
            Register a = getVReg(BE::I64);
            Label    sym(g->name, false, true);
            g_ctx.curBlock->insts.push_back(createUInst(Operator::LA, a, sym));
            emitStore(a, 0);
            return;
        }

        if (ptrOp->getType() == ME::OperandType::REG)
        {
            size_t rid = ptrOp->getRegNum();
            if (g_ctx.mfunc->frameInfo.hasObject(rid))
            {
                Register addr = getVReg(BE::I64);
                auto*    addi = createIInst(Operator::ADDI, addr, PR::sp, new FrameIndexOperand(static_cast<int>(rid)));
                addi->use_ops = true;
                g_ctx.curBlock->insts.push_back(addi);
                emitStore(addr, 0);
                return;
            }
        }

        Register addrReg = materializeOperand(ptrOp, BE::PTR, g_ctx.curBlock);
        emitStore(addrReg, 0);
    }

    void IRIsel::visit(ME::ArithmeticInst& inst) { 
        // TODO("Handle rv64 ir isel for arithmetic instruction"); }
    BE::DataType* dt   = asBEType(inst.dt);
        bool          is32 = (dt == BE::I32);
        bool          isFp = (dt == BE::F32 || dt == BE::F64);

        Register dst = getOrCreateVReg(inst.res->getRegNum(), dt);

        auto* lhsOp = inst.lhs;
        auto* rhsOp = inst.rhs;

        // 先物化 lhs
        Register lhsReg = materializeOperand(lhsOp, dt, g_ctx.curBlock);

        // 检测 rhs 是否立即数
        bool rhsIsImm = rhsOp->getType() == ME::OperandType::IMMEI32 || rhsOp->getType() == ME::OperandType::IMMEI64;
        int  rhsImm   = 0;
        if (rhsIsImm)
        {
            if (rhsOp->getType() == ME::OperandType::IMMEI32)
                rhsImm = static_cast<ME::ImmeI32Operand*>(rhsOp)->value;
            else
                rhsImm = static_cast<int>(static_cast<ME::ImmeI32Operand*>(rhsOp)->value);
        }

        Register rhsReg;
        if (!rhsIsImm) rhsReg = materializeOperand(rhsOp, dt, g_ctx.curBlock);

        auto emitR = [&](Operator op, Register a, Register b) {
            g_ctx.curBlock->insts.push_back(createRInst(op, dst, a, b));
        };
        auto emitI = [&](Operator op, Register a, int imm) {
            g_ctx.curBlock->insts.push_back(createIInst(op, dst, a, imm));
        };

        auto op = inst.opcode;

        if (isFp)
        {
            // 浮点立即数不支持，统一用寄存器
            if (rhsIsImm)
            {
                rhsReg = materializeOperand(rhsOp, dt, g_ctx.curBlock);
                rhsIsImm = false;
            }

            switch (op)
            {
                case ME::Operator::FADD: emitR(Operator::FADD_S, lhsReg, rhsReg); break;
                case ME::Operator::FSUB: emitR(Operator::FSUB_S, lhsReg, rhsReg); break;
                case ME::Operator::FMUL: emitR(Operator::FMUL_S, lhsReg, rhsReg); break;
                case ME::Operator::FDIV: emitR(Operator::FDIV_S, lhsReg, rhsReg); break;
                default: break;
            }
            return;
        }

        // 对于没有立即数形式的整型运算（如 MUL/DIV/MOD），若 rhs 是立即数必须先物化到寄存器。
        if (rhsIsImm && (op == ME::Operator::MUL || op == ME::Operator::DIV || op == ME::Operator::MOD))
        {
            rhsReg   = materializeOperand(rhsOp, dt, g_ctx.curBlock);
            rhsIsImm = false;
        }

        // 整型
        auto asR = [&](Operator rop) {
            if (rhsIsImm)
            {
                // 若无立即数形式，或超范围，则物化后再用 R 型
                if (!immFits12(rhsImm))
                {
                    rhsReg   = materializeOperand(rhsOp, dt, g_ctx.curBlock);
                    rhsIsImm = false;
                }
            }
            if (rhsIsImm)
            {
                Operator iop;
                bool     hasImm = true;
                switch (rop)
                {
                    case Operator::ADD: iop = is32 ? Operator::ADDIW : Operator::ADDI; break;
                    case Operator::SUB: iop = Operator::ADDI; rhsImm = -rhsImm; break;
                    case Operator::AND: iop = Operator::ANDI; break;
                    case Operator::OR: iop = Operator::ORI; break;
                    case Operator::XOR: iop = Operator::XORI; break;
                    case Operator::SLL: iop = is32 ? Operator::SLLIW : Operator::SLLI; break;
                    case Operator::SRA: iop = is32 ? Operator::SRAIW : Operator::SRAI; break;
                    case Operator::SRL: iop = is32 ? Operator::SRLIW : Operator::SRLI; break;
                    default: hasImm = false; break;
                }
                if (hasImm && immFits12(rhsImm))
                {
                    emitI(iop, lhsReg, rhsImm);
                    return;
                }
                rhsReg   = materializeOperand(rhsOp, dt, g_ctx.curBlock);
                rhsIsImm = false;
            }
            emitR(rop, lhsReg, rhsReg);
        };

        switch (op)
        {
            case ME::Operator::ADD: asR(is32 ? Operator::ADDW : Operator::ADD); break;
            case ME::Operator::SUB: asR(is32 ? Operator::SUBW : Operator::SUB); break;
            case ME::Operator::MUL: emitR(is32 ? Operator::MULW : Operator::MUL, lhsReg, rhsReg); break;
            case ME::Operator::DIV: emitR(is32 ? Operator::DIVW : Operator::DIV, lhsReg, rhsReg); break;
            case ME::Operator::MOD: emitR(is32 ? Operator::REMW : Operator::REM, lhsReg, rhsReg); break;
            case ME::Operator::BITAND: asR(Operator::AND); break;
            case ME::Operator::BITXOR: asR(Operator::XOR); break;
            case ME::Operator::SHL: asR(Operator::SLL); break;
            case ME::Operator::ASHR: asR(Operator::SRA); break;
            case ME::Operator::LSHR: asR(Operator::SRL); break;
            default: break;
        }
    }
    void IRIsel::visit(ME::IcmpInst& inst) { 
        // TODO("Handle rv64 ir isel for icmp instruction"); }
    // 结果布尔值保存到 vreg（I32）
        Register dst    = getOrCreateVReg(inst.res->getRegNum(), BE::I32);
        Register lhsReg = materializeOperand(inst.lhs, BE::I64, g_ctx.curBlock);
        Register rhsReg = materializeOperand(inst.rhs, BE::I64, g_ctx.curBlock);

        auto emitR = [&](Operator op, Register a, Register b) {
            g_ctx.curBlock->insts.push_back(createRInst(op, dst, a, b));
        };
        auto emitI = [&](Operator op, Register a, int imm) {
            g_ctx.curBlock->insts.push_back(createIInst(op, dst, a, imm));
        };

        Register tmp = getVReg(BE::I64);

        switch (inst.cond)
        {
            case ME::ICmpOp::EQ:
            {
                // tmp = lhs ^ rhs; dst = (tmp == 0)
                g_ctx.curBlock->insts.push_back(createRInst(Operator::XOR, tmp, lhsReg, rhsReg));
                emitI(Operator::SLTIU, tmp, 1);
                break;
            }
            case ME::ICmpOp::NE:
            {
                g_ctx.curBlock->insts.push_back(createRInst(Operator::XOR, tmp, lhsReg, rhsReg));
                emitR(Operator::SLTU, PR::x0, tmp);
                break;
            }
            case ME::ICmpOp::SGT: emitR(Operator::SLT, rhsReg, lhsReg); break;
            case ME::ICmpOp::SGE:
            {
                g_ctx.curBlock->insts.push_back(createRInst(Operator::SLT, dst, lhsReg, rhsReg));
                g_ctx.curBlock->insts.push_back(createIInst(Operator::XORI, dst, dst, 1));
                break;
            }
            case ME::ICmpOp::SLT: emitR(Operator::SLT, lhsReg, rhsReg); break;
            case ME::ICmpOp::SLE:
            {
                g_ctx.curBlock->insts.push_back(createRInst(Operator::SLT, dst, rhsReg, lhsReg));
                g_ctx.curBlock->insts.push_back(createIInst(Operator::XORI, dst, dst, 1));
                break;
            }
            case ME::ICmpOp::UGT: emitR(Operator::SLTU, rhsReg, lhsReg); break;
            case ME::ICmpOp::UGE:
            {
                g_ctx.curBlock->insts.push_back(createRInst(Operator::SLTU, dst, lhsReg, rhsReg));
                g_ctx.curBlock->insts.push_back(createIInst(Operator::XORI, dst, dst, 1));
                break;
            }
            case ME::ICmpOp::ULT: emitR(Operator::SLTU, lhsReg, rhsReg); break;
            case ME::ICmpOp::ULE:
            {
                g_ctx.curBlock->insts.push_back(createRInst(Operator::SLTU, dst, rhsReg, lhsReg));
                g_ctx.curBlock->insts.push_back(createIInst(Operator::XORI, dst, dst, 1));
                break;
            }
            default: break;
        }
    }
    void IRIsel::visit(ME::FcmpInst& inst) { 
        // TODO("Handle rv64 ir isel for fcmp instruction"); }
    BE::DataType* dt  = asBEType(inst.dt);
        Register      dst = getOrCreateVReg(inst.res->getRegNum(), BE::I32);
        Register      lhs = materializeOperand(inst.lhs, dt, g_ctx.curBlock);
        Register      rhs = materializeOperand(inst.rhs, dt, g_ctx.curBlock);

        auto emitR = [&](Operator op, Register a, Register b) {
            g_ctx.curBlock->insts.push_back(createRInst(op, dst, a, b));
        };

        switch (inst.cond)
        {
            case ME::FCmpOp::OEQ: emitR(Operator::FEQ_S, lhs, rhs); break;
            case ME::FCmpOp::ONE:
            case ME::FCmpOp::UNE:
            {
                emitR(Operator::FEQ_S, lhs, rhs);
                g_ctx.curBlock->insts.push_back(createIInst(Operator::XORI, dst, dst, 1));
                break;
            }
            case ME::FCmpOp::OLT:
            case ME::FCmpOp::ULT: emitR(Operator::FLT_S, lhs, rhs); break;
            case ME::FCmpOp::OLE:
            case ME::FCmpOp::ULE: emitR(Operator::FLE_S, lhs, rhs); break;
            case ME::FCmpOp::OGT:
            case ME::FCmpOp::UGT: emitR(Operator::FLT_S, rhs, lhs); break;
            case ME::FCmpOp::OGE:
            case ME::FCmpOp::UGE: emitR(Operator::FLE_S, rhs, lhs); break;
            default:
            {
                // 其它复杂有序/无序情形：近似处理为“有序且不 NaN”视为 false
                g_ctx.curBlock->insts.push_back(createMove(new RegOperand(dst), 0));
                break;
            }
        }
    }
    void IRIsel::visit(ME::AllocaInst& inst) { 
        // TODO("Handle rv64 ir isel for alloca instruction"); }
        int elemSize = typeSizeBytes(inst.dt);
        int count    = 1;
        for (int d : inst.dims) count *= d;
        int totalSize = std::max(8, elemSize * count);

        size_t irId = inst.res->getRegNum();
        g_ctx.mfunc->frameInfo.createLocalObject(irId, totalSize, 16);
        g_ctx.allocaId[irId] = static_cast<int>(irId);

        Register addr = getOrCreateVReg(irId, BE::PTR);
        auto*    addi = createIInst(Operator::ADDI, addr, PR::sp, new FrameIndexOperand(static_cast<int>(irId)));
        addi->use_ops = true;
        g_ctx.curBlock->insts.push_back(addi);
    }

    void IRIsel::visit(ME::BrCondInst& inst) { 
        // TODO("Handle rv64 ir isel for brcond instruction"); }
    Register condReg = materializeOperand(inst.cond, BE::I32, g_ctx.curBlock);

        auto* trueLabelOp  = static_cast<ME::LabelOperand*>(inst.trueTar);
        auto* falseLabelOp = static_cast<ME::LabelOperand*>(inst.falseTar);
        int   trueId       = static_cast<int>(trueLabelOp->lnum);
        int   falseId      = static_cast<int>(falseLabelOp->lnum);

        Label ltrue(trueId);
        Label lfalse(falseId);

        // bne cond, x0, true
        g_ctx.curBlock->insts.push_back(createBInst(Operator::BNE, condReg, PR::x0, ltrue));
        // j false
        g_ctx.curBlock->insts.push_back(createJInst(Operator::JAL, PR::x0, lfalse));
    }

    void IRIsel::visit(ME::BrUncondInst& inst) { 
        // TODO("Handle rv64 ir isel for bruncond instruction"); }
        auto* targetLabelOp = static_cast<ME::LabelOperand*>(inst.target);
        int   tid           = static_cast<int>(targetLabelOp->lnum);
        Label l(tid);
        g_ctx.curBlock->insts.push_back(createJInst(Operator::JAL, PR::x0, l));
    }
    void IRIsel::visit(ME::CallInst& inst) { 
        // TODO("Handle rv64 ir isel for call instruction"); }
        // 参数拆分：前 8 个整型用 a0-a7，前 8 个浮点用 fa0-fa7，其余（暂未实现）应下压栈
        std::vector<Register> intArgs = {PR::a0, PR::a1, PR::a2, PR::a3, PR::a4, PR::a5, PR::a6, PR::a7};
        std::vector<Register> fpArgs  = {PR::fa0, PR::fa1, PR::fa2, PR::fa3, PR::fa4, PR::fa5, PR::fa6, PR::fa7};
        
        // 使用两阶段准备避免参数寄存器覆盖问题：
        // 阶段1：将所有参数先准备到虚拟寄存器/栈
        // 阶段2：批量复制到参数寄存器
        std::vector<std::pair<Register, Register>> intArgMoves;  // (dest, src)
        std::vector<std::pair<Register, Register>> fpArgMoves;
        int                                         iInt    = 0;
        int                                         iFp     = 0;
        int                                         stackOff = 0;

        for (auto& [argTy, argOp] : inst.args)
        {
            if (!argOp) continue;
            BE::DataType* dt = asBEType(argTy);
            Register      src = materializeOperand(argOp, dt, g_ctx.curBlock);
            bool          isFp = (dt == BE::F32 || dt == BE::F64);

            if (isFp)
            {
                if (iFp < static_cast<int>(fpArgs.size()))
                {
                    // 延迟到阶段2再复制
                    fpArgMoves.emplace_back(fpArgs[iFp++], src);
                    continue;
                }
            }
            else
            {
                if (iInt < static_cast<int>(intArgs.size()))
                {
                    // 延迟到阶段2再复制
                    intArgMoves.emplace_back(intArgs[iInt++], src);
                    continue;
                }
            }

            // 下压栈参数
            int sz      = typeSizeBytes(argTy);
            int aligned = ((sz + 7) / 8) * 8;
            
            // 检查偏移量是否在 12 位立即数范围内 (-2048 ~ 2047)
            if (stackOff >= -2048 && stackOff <= 2047)
            {
                g_ctx.curBlock->insts.push_back(createSInst(pickStoreOp(dt), src, PR::sp, stackOff));
            }
            else
            {
                // 偏移量超出范围，需要先计算地址
                Register addrReg = getVReg(BE::I64);
                g_ctx.curBlock->insts.push_back(createUInst(Operator::LI, addrReg, stackOff));
                g_ctx.curBlock->insts.push_back(createRInst(Operator::ADD, addrReg, PR::sp, addrReg));
                g_ctx.curBlock->insts.push_back(createSInst(pickStoreOp(dt), src, addrReg, 0));
            }
            stackOff += aligned;
        }

        // 阶段2：批量复制到参数寄存器（此时所有源值都已准备好，避免覆盖）
        for (auto& [dest, src] : intArgMoves)
            g_ctx.curBlock->insts.push_back(createMove(new RegOperand(dest), new RegOperand(src)));
        for (auto& [dest, src] : fpArgMoves)
            g_ctx.curBlock->insts.push_back(createMove(new RegOperand(dest), new RegOperand(src)));

        if (stackOff > 0) g_ctx.mfunc->frameInfo.setParamAreaSize(stackOff);

        std::string callee = inst.funcName;
        if (callee == "llvm.memset.p0.i32") callee = "memset";

        g_ctx.curBlock->insts.push_back(
            createCallInst(Operator::CALL, callee, iInt, iFp));

        // 处理返回值
        if (inst.res)
        {
            BE::DataType* dt  = asBEType(inst.retType);
            Register      dst = getOrCreateVReg(inst.res->getRegNum(), dt);
            Register      src = (dt == BE::F32 || dt == BE::F64) ? PR::fa0 : PR::a0;
            g_ctx.curBlock->insts.push_back(createMove(new RegOperand(dst), new RegOperand(src)));
        }
    }
    void IRIsel::visit(ME::RetInst& inst) { 
        // TODO("Handle rv64 ir isel for ret instruction"); }
        // 处理返回值
        if (inst.res)
        {
            BE::DataType* dt  = asBEType(inst.rt);
            Register      val = materializeOperand(inst.res, dt, g_ctx.curBlock);
            Register      dst = (dt == BE::F32 || dt == BE::F64) ? PR::fa0 : PR::a0;
            g_ctx.curBlock->insts.push_back(createMove(new RegOperand(dst), new RegOperand(val)));
        }

        // 简单返回：jalr x0, ra, 0
        g_ctx.curBlock->insts.push_back(createIInst(Operator::JALR, PR::x0, PR::ra, 0));
    }
    void IRIsel::visit(ME::GEPInst& inst) { 
        // TODO("Handle rv64 ir isel for gep instruction"); }
        Register basePtr  = materializeOperand(inst.basePtr, BE::PTR, g_ctx.curBlock);
        Register destPtr  = getOrCreateVReg(inst.res->getRegNum(), BE::PTR);
        int      elemSize = typeSizeBytes(inst.dt);

        int      constOff = 0;
        Register offReg;

        const size_t dimCount = inst.dims.size();

        std::vector<int64_t> suffixProd(dimCount + 1, 1);
        for (int i = static_cast<int>(dimCount) - 1; i >= 0; --i)
            suffixProd[static_cast<size_t>(i)] = suffixProd[static_cast<size_t>(i) + 1] * inst.dims[static_cast<size_t>(i)];

        auto getStrideBytesForIndex = [&](size_t idxPos) -> int {
            if (dimCount == 0) return elemSize;
            if (idxPos < suffixProd.size()) return static_cast<int>(suffixProd[idxPos] * elemSize);
            return elemSize;
        };

        for (size_t i = 0; i < inst.idxs.size(); ++i)
        {
            int strideBytes = getStrideBytesForIndex(i);

            auto* idxOp = inst.idxs[i];
            bool isImm  = (idxOp->getType() == ME::OperandType::IMMEI32);
            int  immVal = isImm ? static_cast<ME::ImmeI32Operand*>(idxOp)->value : 0;

            if (isImm)
            {
                constOff += immVal * strideBytes;
                continue;
            }

            Register idxReg = materializeOperand(idxOp, BE::I64, g_ctx.curBlock);
            Register term   = idxReg;
            if (strideBytes != 1)
            {
                Register strideReg = getVReg(BE::I64);
                g_ctx.curBlock->insts.push_back(createUInst(Operator::LI, strideReg, strideBytes));
                term = getVReg(BE::I64);
                g_ctx.curBlock->insts.push_back(createRInst(Operator::MUL, term, idxReg, strideReg));
            }

            if (!offReg.dt)
                offReg = term;
            else
                g_ctx.curBlock->insts.push_back(createRInst(Operator::ADD, offReg, offReg, term));
        }

        // 把常量偏移加到 offReg 或直接加到基址
        if (constOff != 0 && !offReg.dt)
        {
            if (immFits12(constOff))
                g_ctx.curBlock->insts.push_back(createIInst(Operator::ADDI, destPtr, basePtr, constOff));
            else
            {
                Register immReg = getVReg(BE::I64);
                g_ctx.curBlock->insts.push_back(createUInst(Operator::LI, immReg, constOff));
                g_ctx.curBlock->insts.push_back(createRInst(Operator::ADD, destPtr, basePtr, immReg));
            }
            return;
        }

        if (constOff != 0 && offReg.dt)
            g_ctx.curBlock->insts.push_back(createIInst(Operator::ADDI, offReg, offReg, constOff));

        if (offReg.dt)
            g_ctx.curBlock->insts.push_back(createRInst(Operator::ADD, destPtr, basePtr, offReg));
        else
            g_ctx.curBlock->insts.push_back(createMove(new RegOperand(destPtr), new RegOperand(basePtr)));
    }
    void IRIsel::visit(ME::FP2SIInst& inst) { 
        // TODO("Handle rv64 ir isel for fp2si instruction"); }
        Register dst = getOrCreateVReg(inst.dest->getRegNum(), BE::I32);
        Register src = materializeOperand(inst.src, BE::F32, g_ctx.curBlock);
        g_ctx.curBlock->insts.push_back(createR2Inst(Operator::FCVT_W_S, dst, src));
    }
    void IRIsel::visit(ME::SI2FPInst& inst) { 
        // TODO("Handle rv64 ir isel for si2fp instruction"); }
        Register dst = getOrCreateVReg(inst.dest->getRegNum(), BE::F32);
        Register src = materializeOperand(inst.src, BE::I32, g_ctx.curBlock);
        g_ctx.curBlock->insts.push_back(createR2Inst(Operator::FCVT_S_W, dst, src));
    }
    void IRIsel::visit(ME::ZextInst& inst) { 
        // TODO("Handle rv64 ir isel for zext instruction"); }
        BE::DataType* dstDt = asBEType(inst.to);
        BE::DataType* srcDt = asBEType(inst.from);

        Register dst = getOrCreateVReg(inst.dest->getRegNum(), dstDt);
        Register src = materializeOperand(inst.src, srcDt, g_ctx.curBlock);

        // 32 -> 64 zero-extend uses zext.w; otherwise just copy.
        if (dstDt == BE::I64 && srcDt == BE::I32)
            g_ctx.curBlock->insts.push_back(createR2Inst(Operator::ZEXT_W, dst, src));
        else
            g_ctx.curBlock->insts.push_back(createMove(new RegOperand(dst), new RegOperand(src)));
    }
    void IRIsel::visit(ME::PhiInst& inst) { 
        // TODO("Handle rv64 ir isel for phi instruction"); }
        BE::DataType* dt   = asBEType(inst.dt);
        Register      res  = getOrCreateVReg(inst.res->getRegNum(), dt);
        auto*         phi  = new BE::PhiInst(res);

        for (auto& [lblOp, valOp] : inst.incomingVals)
        {
            auto* l = dynamic_cast<ME::LabelOperand*>(lblOp);
            if (!l || !valOp) continue;

            BE::Operand* src = nullptr;
            switch (valOp->getType())
            {
                case ME::OperandType::REG:
                {
                    Register v = getOrCreateVReg(valOp->getRegNum(), dt);
                    src        = new RegOperand(v);
                    break;
                }
                case ME::OperandType::IMMEI32:
                {
                    int v = static_cast<ME::ImmeI32Operand*>(valOp)->value;
                    src   = new I32Operand(v);
                    break;
                }
                case ME::OperandType::IMMEF32:
                {
                    float f = static_cast<ME::ImmeF32Operand*>(valOp)->value;
                    src     = new F32Operand(f);
                    break;
                }
                default: break;
            }
            if (src) phi->incomingVals[static_cast<uint32_t>(l->lnum)] = src;
        }

        g_ctx.curBlock->insts.push_back(phi);
    }

    void IRIsel::visit(ME::GlbVarDeclInst& inst)
    {
        ERROR("Global variable declarations should not appear in IR during instruction selection.");
    }
    void IRIsel::visit(ME::FuncDeclInst& inst)
    {
        ERROR("Function declarations should not appear in IR during instruction selection.");
    }
    void IRIsel::visit(ME::FuncDefInst& inst)
    {
        ERROR("Function definitions should not appear in IR during instruction selection.");
    }
}  // namespace BE::RV64
