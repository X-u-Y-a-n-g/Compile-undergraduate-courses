import argparse
import subprocess
import os

def execute(command):
    return subprocess.run(command, capture_output=True, text=True)

def execute_with_stdin_out(command):
    return os.system(command)%255

def check_file(file1,file2):
    try:
        result = execute(["diff","--strip-trailing-cr",file1,file2,"-b"])
    except Exception as e:
        print("\033[91mUnknown Error on \033[0m"+file1+", \033[91mPlease check your output file\033[0m")
        return 1
    else:
        # print(result)
        return result.returncode

def add_returncode(file,ret):
    need_newline = False
    with open(file, "r") as f:
        try:
            content = f.read()
        except Exception as e:
            print("\033[91mUnknown Error on \033[0m"+file+", \033[91mPlease check your output file\033[0m")
            return False
        else:
            if len(content) > 0:
                if not content.endswith("\n"):
                    need_newline = True

    with open(file, "a+") as f:
        if need_newline:
            f.write("\n")
        f.write(str(ret))
        f.write("\n")
    return False

# 测试用例的返回值的不要为124或139，否则会导致测试程序误判

def execute_ir(input,output,opt,stdin,stdout,testout):
    result = execute(["timeout","10","./bin/compiler","-llvm","-o",output,opt,input])
    if(result.returncode != 0):
        print("\033[93mCompile Error on \033[0m"+input)
        return 0
    
    result = execute(["clang-15",output,"-c","-o","tmp.o","-w"])
    if(result.returncode != 0):
        print("\033[93mOutPut Error on \033[0m"+input)
        return 0
        
    result = execute(["clang-15","-static","tmp.o","lib/libsysy_x86.a"])
    if(result.returncode != 0):
        result = execute(["rm","-rf","tmp.o"])
        print("\033[93mLink Error on \033[0m"+input)
        return 0
    
    execute(["rm","-rf","tmp.o"])
    result = 0
    if(stdin=="none"):
        result = execute_with_stdin_out("timeout 1 ./a.out > "+testout + " 2>/dev/null")
    else:
        result = execute_with_stdin_out("timeout 1 ./a.out < "+stdin+" > "+testout + " 2>/dev/null")
    if(result == 124):
        print("\033[93mTime Limit Execced on \033[0m"+input)
        return 0
    elif(result == 139):
        print("\033[95mRunTime Error on \033[0m"+input)
        return 0
    
    add_returncode(testout,result)
    
    if(check_file(testout,stdout)==0):
        print("\033[92mCorrect Answer on \033[0m"+input)
        return 1
    else:
        print("\033[91mWrong Answer on \033[0m"+input)
        return 0

def check_mem2reg(result_ll, file):
    """检查 mem2reg：无 alloca，且存在 phi（跨块情形需要 phi）。"""
    try:
        with open(result_ll) as res:
            lines = res.readlines()
    except Exception:
        print("\033[91mUnknown Error on \033[0m"+result_ll+", \033[91mPlease check your output file\033[0m")
        return

    has_alloca = any("alloca" in line for line in lines)
    has_phi = any("phi" in line for line in lines)

    if has_alloca:
        print("\033[91mOptimize Test Failed on \033[0m"+file+" (alloca remains)")
    elif not has_phi:
        print("\033[93mOptimize Test Warning on \033[0m"+file+" (no phi found; mem2reg may be incomplete)")
    else:
        print("\033[92mOptimize Test Passed on \033[0m"+file)

def check_adce(result_ll, file):
    """检查 ADCE：简单探测是否仍保留显式 dead 代码片段。"""
    try:
        with open(result_ll) as res:
            lines = res.readlines()
    except Exception:
        print("\033[91mUnknown Error on \033[0m"+result_ll+", \033[91mPlease check your output file\033[0m")
        return

    # 朴素规则：若仍有函数/块名称包含 "dead" 或明显未删去的 unreachable 片段则提示失败。
    has_dead_symbol = any("dead" in line and "define" in line for line in lines)
    unreachable_cnt = sum(1 for line in lines if "unreachable" in line)

    if has_dead_symbol or unreachable_cnt > 5:
        print("\033[91mOptimize Test Failed on \033[0m"+file+" (dead code seems intact)")
    else:
        print("\033[92mOptimize Test Passed on \033[0m"+file)

input_folders = ["basic_mem2reg","mem2reg","eliUnreachablebb","adce","sccp","scalar_licm","scalar_cse"]
output_folder = "test_output"
opt_arg = "-O1"

for input_name in input_folders: 
    input_folder = "testcase/optimize/" + input_name   
    for file in os.listdir(input_folder):
        if(file.endswith(".sy")):
            name = file.split(".")[0]
            input = name+".in"
            output = name+".out"
            if(os.path.exists(input_folder + '/' + name + ".in")):
                execute_ir(input_folder+'/'+file, output_folder+'/'+name+".ll", opt_arg, input_folder+'/'+input, input_folder+'/'+output, "tmp.out")
            else:
                execute_ir(input_folder+'/'+file, output_folder+'/'+name+".ll", opt_arg, "none", input_folder+'/'+output, "tmp.out")
            if(input_name=="eliUnreachablebb"):
                result_ll = name + ".ll"
                stats = os.stat(output_folder+"/"+result_ll)
                if(stats.st_size > 8000):
                    print("\033[91mOptimize Test Failed on\033[0m"+file)    
                else:
                    print("\033[92mOptimize Test Passed on \033[0m"+file)   
            if(input_name=="basic_mem2reg"):
                result_ll = name + ".ll"
                is_alloca=0
                with open(output_folder+"/"+result_ll) as res:
                    try:
                        resfile = res.readlines()
                    except Exception as e:
                        print("\033[91mUnknown Error on \033[0m"+result_ll+", \033[91mPlease check your output file\033[0m")
                    else:
                        for line in resfile:
                            if "alloca" in line:
                                print("\033[91mOptimize Test Failed on \033[0m"+file)
                                is_alloca=1
                                break  
                        if(is_alloca==0):
                            print("\033[92mOptimize Test Passed on \033[0m"+file)  
            if(input_name=="mem2reg"):
                result_ll = output_folder + "/" + name + ".ll"
                check_mem2reg(result_ll, file)
            if(input_name=="adce"):
                result_ll = output_folder + "/" + name + ".ll"
                check_adce(result_ll, file)
    
os.system("rm tmp.out")
os.system("rm a.out")
