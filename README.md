# 1. 编译选项 ---打开关闭日志

  # 1.1 lwip日志： 
     文件： gazelle/lwip-2.1.3/src/include/lwipopts.h
     line: 53 - 74
     以下宏： 0 表示关闭日志  1 表示打开日志

          /// 关闭/打开 lwip 自定义日志
          #define GAZELLE_USE_MY_LWIP_LOG 0

          /// 关闭/打开 pcb自定义日志
          #define GAZELLE_TCPPCB_DEBUG 0

          /// 关闭/打开lwip系统日志
          #define LWIP_DEBUG 0

  # 1.2 lstack日志： 
     文件： gazelle_code/src/lstack/include/lstack_log.h
     line: 43
     以下宏： 0 表示关闭日志  1 表示打开日志

          /// 关闭/打开 lstack 自定义日志
          #define GAZELLE_USE_MY_LSTACK_LOG 1

  # 1.3 ltran日志： 
     文件： gazelle_code/src/ltran/ltran_log.h
     line: 48
     以下宏： 0 表示关闭日志  1 表示打开日志

          /// 关闭/打开 ltran 自定义日志
          #define GAZELLE_USE_MY_LTRAN_LOG 1

# 2. 编译lwip
     cd lwip-2.1.3/src
     make clean
     make && make install

# 3. 编译gazelle (需先编译lwip)
      cd gazelle_code/build
      ./build.sh

# 4. 编译test (可选)
      cd gazelle_code/test
      mkdir build
      cd ./build
      cmake ..
      make

      编译后生成的测试程序在： gazelle_code/test/build/bin

      # 3.1 raw_tcp_s, raw_tcp_c : 基于epoll的多线程非阻塞socket测试程序
         运行: 
               ./raw_tcp_s -b 192.168.120.109:5000 -i 3
                  说明: 监听地址: 192.168.120.109:5000, 3线程
                  参数:
                    -b: 监听地址 IP:PORT
                    -i: 线程数(连接会被平均分配到各线程)
                    -h: 帮助信息

               ./raw_tcp_c -a 192.168.120.109:5000 -n 2 -i 5 -d 256B -k 1KB -S 1s
                  说明: 2线程，总计5个连接, 发送256字节，应答1KB
                  参数:
                    -a: 服务端地址 IP:PORT
                    -i: 线程数
                    -n: 连接数(连接数会被平均分配到各线程)
                    -d: 发送数据长度
                    -k: 应答数据长度
                    -S: 指定qps等性能指标输出时间间隔
                    -h: 帮助信息

      # 3.2 raw_tcp2_s, raw_tcp2_c : 基于epoll的多线程非阻塞socket测试程序(raw_tcp加强版)
         运行: 
               ./raw_tcp2_s -b 192.168.120.109:5000 -i 1
                 说明: 监听地址: 192.168.120.109:5000, 1线程
                 参数:
                    -b: 监听地址 IP:PORT
                    -i: 线程数(连接会被平均分配到各线程)
                    -h: 帮助信息

               ./raw_tcp2_c -a 192.168.120.109:5000 -n 1 -i 1 -d 256B -k 512B -S 1s
                  说明: 1线程，总计1个连接, 发送256字节，应答512字节

               ./raw_tcp2_c -a 192.168.120.109:5000 -n 1 -i 1 -R -P 10ms -S 1s
                  说明: 1线程，总计1个连接, ping间隔10毫秒，发送随机长度字节，应答随机长度字节

                  参数:
                    -a: 服务端地址 IP:PORT
                    -i: 线程数
                    -n: 连接数(连接数会被平均分配到各线程)
                    -d: 发送数据长度
                    -k: 应答数据长度
                    -S: 指定qps等性能指标输出时间间隔
                    -R: (加强版新增参数)随机生成发送数据长度和应答数据长度(-d, -k 参数将被忽略)
                    -P: (加强版新增参数)指定ping时间间隔(s, ms, us)
                    -h: 帮助信息

      # 3.3 block_tcp_s, block_tcp_c : 多线程阻塞模式socket测试程序(1连接1线程)
         运行: 
               ./block_tcp_s -b 192.168.120.109:5555
               ./block_tcp_c -a 192.168.120.109:5555 -n 1 -d 512B -k 1460B -S 1s -P 1s

# 4. 
