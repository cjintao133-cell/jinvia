/* count_char：string 占 (ptr,len) 两槽，ch 占一槽。 */
int count_char(char *s, int n, int ch) {
    int i = 0;
    int c = 0;
    while (i < n) {
        if (s[i] == ch) c = c + 1;
        i = i + 1;
    }
    return c;
}
