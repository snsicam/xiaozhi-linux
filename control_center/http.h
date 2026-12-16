#ifndef _HTTP_H_
#define _HTTP_H_

#include <string>

typedef struct http_data_t {
    std::string url;
    std::string post;
    std::string headers;
} http_data_t, *p_http_data_t;

/**
 * 激活设备 / 查询激活状态
 * 
 * @param pHttpData    http连接数据
 * @param codebuf      输出：如果返回 1，这里存服务端下发的 activation.code
 * @param ws_token_out 可选输出：服务端返回的 websocket.token（用于构造 WS 鉴权头），传 nullptr 忽略
 * @return 0-已激活（有 websocket.token）, 1-需要激活（有 activation.code）, -1-请求失败
 */
int active_device(p_http_data_t pHttpData, char *codebuf, std::string *ws_token_out = nullptr);

#endif