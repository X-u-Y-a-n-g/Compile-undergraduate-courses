%{
    #include <frontend/parser/yacc.h>
    #include <frontend/parser/scanner.h>
    #include <frontend/parser/location.hh>
    #include <frontend/parser/parser.h>
    #include <stdexcept>
    #include <string>
    #include <limits>      
    #include <cmath>       

    using namespace FE;     // 使用前端命名空间

    static location loc;        // 静态位置变量，用于跟踪当前词法单元的位置

    // YY_USER_ACTION 宏会自动插入到每个规则的代码块开头
    // 如下方的 "int"               { RETT(INT, loc) }
    // 实际上会被转换为
    // "int"               { loc.step(); loc.columns(yyleng); RETT(INT, loc) }
    // 这样就能自动更新 loc 的位置
    // yyleng 是当前匹配的字符串的长度
    #define YY_USER_ACTION   \
        loc.step();          \
        loc.columns(yyleng);            // 更新列号

    #define yywrap() 1                  // 文件结束时返回1，表示不需要继续读取
    #define RETT(x, y) \
        return YaccParser::make_##x(y); // 返回token的宏定义，简化代码编写

    #define TAB_WIDTH 4                 // 定义Tab宽度为4

    int handleTab();                    // 处理Tab
    long long convertToInt(const char* str, const char end, bool& isLongLong);      // 整数转换
    float convertToFloatDec(const char* str);       // 十进制浮点数转换
    float convertToFloatHex(const char* str);       // 十六进制浮点数转换
%}

%option c++                      
%option noyywrap debug              
%option yyclass="Scanner"           
%option prefix="Yacc_"              

%%

%{
/*
在词法分析中，你需要重点考虑result的四种类型，分别为int_token, float_token, string_token, symbol_token。
之所以要定义这四种类型，是因为我们只返回这个token的类型是不够的，我们还需要知道这个token的属性。
例如我们需要知道INT_CONST具体的值是多少。
如果你需要其它 token，需要先到 yacc.y 中定义 token，然后在这里实现。

TODO(Lab1)：参考SysY2022的定义，实现更多的词法，如浮点数、十六进制/八进制数等
*/
%}


\n              {
                    loc.lines(yyleng);
                    loc.step(); /* 换行符处理 */
                }


[ \f\r\v]+    { /* empty */ }   /*空白字符处理（除制表符外）
" "（纯空格字符串）
"\f"（换页符）
"\r"（回车）
"\v"（垂直制表符）
empty进行忽略*/


[\t]    {
    loc.columns(handleTab());   /*制表符Tab处理调用函数*/
}


"if"                { RETT(IF, loc) }  /*关键字处理*/
"else"              { RETT(ELSE, loc) }
"for"               { RETT(FOR, loc) }
"while"             { RETT(WHILE, loc) }
"continue"          { RETT(CONTINUE, loc) }
"break"             { RETT(BREAK, loc) }
"switch"            { RETT(SWITCH, loc) }
"case"              { RETT(CASE, loc) }
"goto"              { RETT(GOTO, loc) }
"do"                { RETT(DO, loc) }
"return"            { RETT(RETURN, loc) }

"const"             { RETT(CONST, loc) }

";"                 { RETT(SEMICOLON, loc) }
","                 { RETT(COMMA, loc) }


"int"               { RETT(INT, loc) } /*添加定义*/
"float"             { RETT(FLOAT, loc) }
"void"              { RETT(VOID, loc) }
"char"              { RETT(CHAR, loc) }
"long"              { RETT(LONG, loc) }


"+"                 { RETT(PLUS, loc) } /*运算符定义*/
"-"                 { RETT(MINUS, loc) }
"*"                 { RETT(STAR, loc) }
"/"                 { RETT(SLASH, loc) }
"%"                 { RETT(MOD, loc) }

"="                 { RETT(ASSIGN, loc) }
"=="                { RETT(EQ, loc) }
"!="                { RETT(NE, loc) }
"<"                 { RETT(LT, loc) }
"<="                { RETT(LE, loc) }
">"                 { RETT(GT, loc) }
">="                { RETT(GE, loc) }

"&&"                { RETT(AND, loc) }
"||"                { RETT(OR, loc) }
"!"                 { RETT(NOT, loc) }

"&"                 { RETT(BIT_AND, loc) }
"|"                 { RETT(BIT_OR, loc) }
"~"                 { RETT(BIT_NOT, loc) }



"//".*              {      /* 单行注释处理 */
    auto str = std::string(yytext);
    // return YaccParser::make_SLASH_COMMENT(str, loc);  //思考为什么要把这一行注释掉
} /* 注释掉return语句是因为注释不需要返回token给语法分析器
注释应该被词法分析器直接忽略，不参与语法分析*/


"/*"([^*]|\*+[^*/])*\*+"/" {  
    //TODO(Lab1)：实现多行注释的处理，包括修改上方的匹配规则
    // 多行注释：以/*开始，以*/结束，中间可以包含任意字符
    // 需要正确处理换行符
    for (int i = 0; i < yyleng; i++) {
        if (yytext[i] == '\n') {
            loc.lines(1);
            loc.step();
        }
    }
    auto str = std::string(yytext);
    // return YaccParser::make_MULTI_COMMENT(str, loc);  模仿单行注释，需要思考为什么被注释
}


[A-Za-z_]+[A-Za-z0-9_]* {
    auto str = std::string(yytext);
    return YaccParser::make_IDENT(str, loc); 
}/*标识符识别
[A-Za-z_]：匹配​一个​​大写字母（A-Z）、小写字母（a-z）或下划线（_）。
[A-Za-z_]+：匹配至少一个​​字母或下划线（即标识符必须以字母或下划线开头）。
[A-Za-z0-9_]*：匹配​​零个或多个​​字母、数字（0-9）或下划线（即标识符的后续字符可以是字母、数字或下划线）。
整体规则：[A-Za-z_]+[A-Za-z0-9_]*表示​标识符必须以字母或下划线开头，后面可以跟字母、数字或下划线​​。
*/


\"[^\"]*\"          { 
    std::string str(yytext);
    if (!str.empty()) str = str.substr(1, str.size() - 2);
    return YaccParser::make_STR_CONST(str, loc); 
}/*字符串常量
\"：匹配一个双引号（"），由于双引号在正则中是特殊字符，需要用反斜杠转义。
[^\"]*：匹配零个或多个​​不是双引号的任意字符。
\"：匹配结尾的双引号。

限制：​​
这个规则有一个重要限制：​​不支持转义字符​​。例如：
"he said \"hello\""会被错误地匹配为三个部分：
"he said \"
hello
""
*/

0[xX]([0-9a-fA-F]+(\.[0-9a-fA-F]*)?|\.[0-9a-fA-F]+)[pP][+-]?[0-9]+  { /* 十六进制浮点数 */
    try {
        float value = convertToFloatHex(yytext);
        return YaccParser::make_FLOAT_CONST(value, loc);
    } catch (const std::exception& e) {
        _parser.reportError(loc, std::string("Error parsing hexadecimal int: ") + e.what());
        auto str = std::string(yytext);
        return YaccParser::make_ERR_TOKEN(str, loc);
    }
}


0[xX][0-9a-fA-F]+ {    /* 十六进制整数 */
    try {
        bool isLL = false;
        long long result = convertToInt(yytext, '\0', isLL);
        if (isLL) return YaccParser::make_LL_CONST(result, loc);
        return YaccParser::make_INT_CONST(static_cast<int>(result), loc);
    } catch (const std::exception& e) {
        _parser.reportError(loc, std::string("Error parsing hexadecimal int: ") + e.what());
        auto str = std::string(yytext);
        return YaccParser::make_ERR_TOKEN(str, loc);
    }
}


0[0-7]+ {  /* 八进制 */
    try {
        bool isLL = false;
        long long result = convertToInt(yytext, '\0', isLL);
        if (isLL) return YaccParser::make_LL_CONST(result, loc);
        return YaccParser::make_INT_CONST(static_cast<int>(result), loc);
    } catch (...) {
        _parser.reportError(loc, "Error parsing octal int");
        auto str = std::string(yytext);
        return YaccParser::make_ERR_TOKEN(str, loc);
    }
}

(([0-9]*\.[0-9]+|[0-9]+\.[0-9]*)([eE][+-]?[0-9]+)?[fF]?)|([0-9]+[eE][+-]?[0-9]+[fF]?) { /* 浮点数 */
    try {
        float value = convertToFloatDec(yytext);
        return YaccParser::make_FLOAT_CONST(value, loc);
    } catch (...) {
        _parser.reportError(loc, "Error parsing float literal");
        auto str = std::string(yytext);
        return YaccParser::make_ERR_TOKEN(str, loc);
    }
}

[1-9][0-9]* { /* 十进制数 */
    try {
        bool isLL = false;
        long long result = convertToInt(yytext, '\0', isLL);
        if (isLL) {
            return YaccParser::make_LL_CONST(result, loc);
        }else{
            return YaccParser::make_INT_CONST(static_cast<int>(result), loc);
        }
    } catch (const std::exception& e) {
        _parser.reportError(loc, std::string("Error parsing hexadecimal int: ") + e.what());
        auto str = std::string(yytext);
        return YaccParser::make_ERR_TOKEN(str, loc);
    }
}

0 { /* 单独的零 */
    return YaccParser::make_INT_CONST(0, loc);
}

"("                 { RETT(LPAREN, loc) } /* 各种括号 */
")"                 { RETT(RPAREN, loc) }
"["                 { RETT(LBRACKET, loc) }
"]"                 { RETT(RBRACKET, loc) }
"{"                 { RETT(LBRACE, loc) }
"}"                 { RETT(RBRACE, loc) }

<<EOF>>         { RETT(END, loc); }

%%

/*
Tab处理函数
处理制表符，计算其在当前位置应占用的列数
制表符会将光标移动到下一个制表位（TAB_WIDTH的倍数位置）
示例（TAB_WIDTH=4）：
当前列位置1，遇到\t -> 移动到第4列，占用3列
当前列位置3，遇到\t -> 移动到第4列，占用1列  
当前列位置4，遇到\t -> 移动到第8列，占用4列
*/
int handleTab()
{
    // 该函数用于处理制表符，根据当前位置计算制表符应占用的列数
    // 如，在TAB_WIDTH为4的情况下：
    // 对于" \t"，则会对 '\t' 返回 3
    // 对于"   \t"，则会对 '\t' 返回 1
    // 对于"    \t"，则会对 '\t' 返回 4

    int& c = loc.begin.column;
    return TAB_WIDTH - ((c - 1) % TAB_WIDTH) - 1;
}

/*
str待转换的字符串
end结束字符（通常为'\0'）
isLongLong输出参数，指示结果是否超出int范围
return返回转换后的长整型数值
*/
long long convertToInt(const char* str, const char end, bool& isLongLong)
{
    // 该函数用于将字符串转换为整数，能正确处理格式无误的十进制、十六进制和八进制整数
    // 接受一个 isLongLong 引用参数，用于指示结果是否超出 int 范围

    int         base       = 10;            // 默认十进制
    long long   result     = 0;
    int         isNegative = 0;             // 是否为负数
    const char* ptr        = str;
    static int  zeroOffset = '0';           // 数字字符偏移
    static int  aOffset    = 'a' - 10;      // 小写字母偏移
    static int  AOffset    = 'A' - 10;
    int*        offset     = NULL;
    isLongLong             = false;

    if (*ptr == '-')
    {
        isNegative = 1;
        ++ptr;
    }
    else if (*ptr == '+') { ++ptr; }

    if (ptr[0] == '0' && (ptr[1] == 'x' || ptr[1] == 'X'))
    {
        base = 16;      // 十六进制
        ptr += 2;
    }
    else if (ptr[0] == '0')
    {
        base = 8;       // 八进制
        ptr += 1;
    }

    // 逐位转换
    while (*ptr != end)
    {
        int value = 0;

        // 根据进制选择合适的字符偏移
        if (base == 16)
        {
            if (*ptr >= '0' && *ptr <= '9')
                offset = &zeroOffset;
            else if (*ptr >= 'a' && *ptr <= 'f')
                offset = &aOffset;
            else if (*ptr >= 'A' && *ptr <= 'F')
                offset = &AOffset;
        }
        else { offset = &zeroOffset; }

        value  = *ptr - *offset;
        result = result * base + value;
        ++ptr;
    }

    // 应用符号
    if (isNegative) result = -result;

    // 检查是否超出int范围
    if (result > std::numeric_limits<int>::max() || result < std::numeric_limits<int>::min())
    {
        isLongLong = true;
        if (result > std::numeric_limits<long long>::max() || result < std::numeric_limits<long long>::min())
        {
            throw std::out_of_range(str + std::string(" overflow or underflow for long long"));
        }
    }

    return result;
}

float convertToFloatDec(const char* str)
{
    // 该函数用于将字符串转换为浮点数，能正确处理格式无误的十进制浮点数

    const char* head = str;
    if (str == NULL) { return 0.0f; }

    int sign = 1;
    if (*str == '-')
    {
        sign = -1;
        str++;
    }
    else if (*str == '+') { str++; }

    // 解析整数部分
    double integerPart = 0.0;
    while (isdigit(*str))
    {
        integerPart = integerPart * 10 + (*str - '0');
        str++;
    }

    // 解析小数部分
    double fractionPart = 0.0;
    if (*str == '.')
    {
        str++;
        double divisor = 10.0;
        while (isdigit(*str))
        {
            fractionPart += (*str - '0') / divisor;
            divisor *= 10.0;
            str++;
        }
    }

    double value = integerPart + fractionPart;

    // 解析科学计数法指数部分
    if (*str == 'e' || *str == 'E')
    {
        str++;
        int expSign = 1;
        if (*str == '-')
        {
            expSign = -1;
            str++;
        }
        else if (*str == '+') { str++; }

        int exponent = 0;
        while (isdigit(*str))
        {
            exponent = exponent * 10 + (*str - '0');
            str++;
        }

        value *= pow(10, expSign * exponent);       // 应用指数
    }

    value = sign * value;           // 应用符号

    // 检查是否超出float范围
    if (value > std::numeric_limits<float>::max() || value < -std::numeric_limits<float>::max())
    {
        throw std::out_of_range(
            head + ((value > std::numeric_limits<float>::max()) ? std::string(" overflow") : std::string(" underflow")));
    }

    return static_cast<float>(value);
}

float convertToFloatHex(const char* str)
{
    // 该函数用于将字符串转换为浮点数，能正确处理格式无误的十六进制浮点数

    const char* head = str;
    if (str == NULL) { return 0.0f; }

    int sign = 1;
    if (*str == '-')
    {
        sign = -1;
        str++;
    }
    else if (*str == '+') { str++; }

    if (*str == '0' && (*(str + 1) == 'x' || *(str + 1) == 'X')) { str += 2; }

    unsigned long long integerPart = 0;
    while (isxdigit(*str))
    {
        int digit = 0;
        if (isdigit(*str)) { digit = (*str - '0'); }
        else if (*str >= 'a' && *str <= 'f') { digit = (*str - 'a' + 10); }
        else if (*str >= 'A' && *str <= 'F') { digit = (*str - 'A' + 10); }
        integerPart = integerPart * 16 + digit;
        str++;
    }

    double fractionPart = 0.0;
    if (*str == '.')
    {
        str++;
        unsigned long long numerator   = 0;
        unsigned long long denominator = 1;
        while (isxdigit(*str))
        {
            int digit = 0;
            if (isdigit(*str)) { digit = (*str - '0'); }
            else if (*str >= 'a' && *str <= 'f') { digit = (*str - 'a' + 10); }
            else if (*str >= 'A' && *str <= 'F') { digit = (*str - 'A' + 10); }
            numerator = numerator * 16 + digit;
            denominator *= 16;
            str++;
        }
        fractionPart = (double)numerator / (double)denominator;
    }

    double value = (double)integerPart + fractionPart;

    if (*str == 'p' || *str == 'P')
    {
        str++;
        int expSign = 1;
        if (*str == '-')
        {
            expSign = -1;
            str++;
        }
        else if (*str == '+') { str++; }

        int exponent = 0;
        while (isdigit(*str))
        {
            exponent = exponent * 10 + (*str - '0');
            str++;
        }

        value *= pow(2, expSign * exponent);
    }

    value = sign * value;

    if (value > std::numeric_limits<float>::max() || value < -std::numeric_limits<float>::max())
    {
        throw std::out_of_range(
            head + ((value > std::numeric_limits<float>::max()) ? std::string(" overflow") : std::string(" underflow")));
    }

    return static_cast<float>(value);
}
