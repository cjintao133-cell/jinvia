/* strlen_c：字符串参数以 (ptr, len) 两个槽传入线性内存。 */
int strlen_c(char *s, int n) {
    int i = 0;
    while (i < n && s[i] != 0) i = i + 1;
    return i;
}
