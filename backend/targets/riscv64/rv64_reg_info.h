#ifndef __BACKEND_TARGETS_RISCV64_RV64_REG_INFO_H__
#define __BACKEND_TARGETS_RISCV64_RV64_REG_INFO_H__

#include <backend/target/target_reg_info.h>
#include <backend/targets/riscv64/rv64_defs.h>
#include <map>

namespace BE::Targeting::RV64
{
    class RegInfo : public TargetRegInfo
    {
      public:
        RegInfo() { 
          // TODO("实现 RegInfo 的构造，如有必要"); }

          // int/float regs
          for (int i = 0; i < 32; ++i) ints_.push_back(i);
          for (int i = 32; i < 64; ++i) floats_.push_back(i);

          // args
          for (int r = 10; r <= 17; ++r) intArgs_.push_back(r);    // a0-a7
          for (int r = 42; r <= 49; ++r) floatArgs_.push_back(r);  // fa0-fa7

          // callee saved
          calleeSavedInt_ = {8, 9, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27};          // s0-s11
          calleeSavedFloat_ = {40, 41, 50, 51, 52, 53, 54, 55, 56, 57, 58, 59};      // fs0-fs11

          reserved_.push_back(zero_);
          reserved_.push_back(ra_);
          reserved_.push_back(sp_);
          // ABI-defined special purpose registers: do not allocate.
          reserved_.push_back(3);  // gp
          reserved_.push_back(4);  // tp
          reserved_.push_back(8);  // fp

          // Reserve dedicated scratch registers for spill/reload and other lowering needs.
          // This avoids situations where multiple spilled operands inside one instruction
          // get rewritten to the same physical register.
          reserved_.push_back(5);  // t0
          reserved_.push_back(6);  // t1
          reserved_.push_back(7);  // t2
          // Extra scratch strictly reserved for post-RA lowering (stack_lowering) so it will never
          // conflict with LinearScanRA's dedicated scratch set (t0/t1/t2).
          reserved_.push_back(28); // t3
          reserved_.push_back(32); // ft0
          reserved_.push_back(33); // ft1
          reserved_.push_back(34); // ft2
        }

        int spRegId() const override { 
          // TODO("实现 spRegId"); }
          return sp_; 
        }
        int raRegId() const override { 
          // TODO("实现 raRegId"); }
          return ra_; 
        }
        int zeroRegId() const override { 
          // TODO("实现 zeroRegId"); }
          return zero_; 
        }

        const std::vector<int>& intArgRegs() const override { 
          // TODO("实现 intArgRegs"); }
          return intArgs_; 
        }
        const std::vector<int>& floatArgRegs() const override { 
          // TODO("实现 floatArgRegs"); }
          return floatArgs_; 
        }

        const std::vector<int>& calleeSavedIntRegs() const override { 
          // TODO("实现 calleeSavedIntRegs"); }
          return calleeSavedInt_; 
        }
        const std::vector<int>& calleeSavedFloatRegs() const override { 
          // TODO("实现 calleeSavedFloatRegs"); }
          return calleeSavedFloat_; 
        }
        const std::vector<int>& reservedRegs() const override { 
          // TODO("实现 reservedRegs"); }
          return reserved_; 
        }
        const std::vector<int>& intRegs() const override { 
          // TODO("实现 intRegs"); }
          return ints_; 
        }
        const std::vector<int>& floatRegs() const override { 
          // TODO("实现 floatRegs"); }
          return floats_; 
        }
      private:
        int               sp_   = 2;
        int               ra_   = 1;
        int               zero_ = 0;
        std::vector<int>  intArgs_;
        std::vector<int>  floatArgs_;
        std::vector<int>  calleeSavedInt_;
        std::vector<int>  calleeSavedFloat_;
        std::vector<int>  reserved_;
        std::vector<int>  ints_;
        std::vector<int>  floats_;
    };
}  // namespace BE::Targeting::RV64

#endif  // __BACKEND_TARGETS_RISCV64_RV64_REG_INFO_H__
