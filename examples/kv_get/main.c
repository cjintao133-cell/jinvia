/* kv_get：解析 "a=1;b=2" 这类配置串，返回 key 对应的整数；找不到返回 -1。
 * 只用 0..255 的 char 与整数运算，不依赖 libc。 */
int kv_get(char *data, int dn, char *key, int kn) {
    int i = 0;
    while (i < dn) {
        int j = 0;
        while (j < kn && i + j < dn && data[i + j] == key[j]) j = j + 1;
        if (j == kn) {
            int k = i + kn;
            if (k < dn && data[k] == 61) {          /* '=' */
                int v = 0;
                int neg = 0;
                k = k + 1;
                if (k < dn && data[k] == 45) { neg = 1; k = k + 1; }  /* '-' */
                while (k < dn && data[k] >= 48 && data[k] <= 57) {     /* '0'..'9' */
                    v = v * 10 + (data[k] - 48);
                    k = k + 1;
                }
                if (neg) return 0 - v;
                return v;
            }
        }
        while (i < dn && data[i] != 59) i = i + 1;   /* ';' */
        i = i + 1;
    }
    return -1;
}
