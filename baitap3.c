#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <netdb.h>
#include <poll.h>

#define MAX_CLIENTS 1000
#define MAX_TOPICS_PER_CLIENT 10
#define PORT 9000
#define BUF_SIZE 1024

// Cấu trúc lưu trữ thông tin của từng client
struct ClientInfo {
    int fd;
    char topics[MAX_TOPICS_PER_CLIENT][64]; 
    int topic_count;
};

int main() {
    int listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (listener == -1) {
        perror("socket() failed");
        return 1;
    }
    
    // Tránh lỗi "Address already in use" khi chạy lại server nhiều lần
    if (setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &(int){1}, sizeof(int))) {
        perror("setsockopt() failed");
        close(listener);
        return 1;
    }
    
    struct sockaddr_in addr = {0};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(PORT);
    
    if (bind(listener, (struct sockaddr *)&addr, sizeof(addr))) {
        perror("bind() failed");
        close(listener);
        return 1;
    }
    
    if (listen(listener, 10)) {
        perror("listen() failed");
        close(listener);
        return 1;
    }
    
    printf("PUB/SUB Server dang lang nghe o cong %d...\n", PORT);
    
    struct pollfd fds[MAX_CLIENTS];
    struct ClientInfo clients[MAX_CLIENTS]; 
    int nfds = 1;

    fds[0].fd = listener;
    fds[0].events = POLLIN;
    clients[0].fd = listener; 

    char buf[BUF_SIZE];

    while (1) {
        int ret = poll(fds, nfds, -1);
        if (ret < 0) {
            perror("poll() failed");
            break;
        }

        // Xử lý kết nối mới
        if (fds[0].revents & POLLIN) {
            int client = accept(listener, NULL, NULL);
            if (client < 0) {
                perror("accept() failed");
                continue;
            }

            if (nfds < MAX_CLIENTS) {
                printf("New client connected: FD %d\n", client);
                
                fds[nfds].fd = client;
                fds[nfds].events = POLLIN;
                
                clients[nfds].fd = client;
                clients[nfds].topic_count = 0;
                
                nfds++;
            } else {
                printf("Server full, tu choi FD %d\n", client);
                close(client);
            }
        }

        // Xử lý dữ liệu từ các client
        for (int i = 1; i < nfds; i++) {
            if (fds[i].revents & POLLIN) {
                int len = recv(fds[i].fd, buf, sizeof(buf) - 1, 0);
                
                if (len <= 0) {
                    printf("Client FD %d ngat ket noi.\n", fds[i].fd);
                    close(fds[i].fd);
                    
                    // Xóa client bằng cách thế chỗ bằng client cuối cùng trong mảng
                    fds[i] = fds[nfds - 1];
                    clients[i] = clients[nfds - 1];
                    
                    nfds--; 
                    i--;    
                    continue;
                }

                buf[len] = '\0'; 
                // Xóa ký tự xuống dòng (\r, \n) ở cuối chuỗi
                buf[strcspn(buf, "\r\n")] = 0;

                char topic[64];
                char msg[BUF_SIZE];

                // CHỨC NĂNG 1: Client gửi SUB <topic>
                if (sscanf(buf, "SUB %63s", topic) == 1) {
                    int t_count = clients[i].topic_count;
                    if (t_count < MAX_TOPICS_PER_CLIENT) {
                        int already_sub = 0;
                        for(int j = 0; j < t_count; j++) {
                            if(strcmp(clients[i].topics[j], topic) == 0) {
                                already_sub = 1; 
                                break;
                            }
                        }
                        
                        if(!already_sub) {
                            strcpy(clients[i].topics[t_count], topic);
                            clients[i].topic_count++;
                            printf("-> Client FD %d dang ky nhan topic: [%s]\n", clients[i].fd, topic);
                            send(clients[i].fd, "OK SUB\n", 7, 0);
                        } else {
                            send(clients[i].fd, "INFO: Da dang ky topic nay roi\n", 31, 0);
                        }
                    } else {
                        send(clients[i].fd, "ERROR: Topic limit reached\n", 27, 0);
                    }
                }
                
                // CHỨC NĂNG 2: Client gửi UNSUB <topic> (Phần được bổ sung)
                else if (sscanf(buf, "UNSUB %63s", topic) == 1) {
                    int found = 0;
                    for (int j = 0; j < clients[i].topic_count; j++) {
                        if (strcmp(clients[i].topics[j], topic) == 0) {
                            // Xóa topic bằng cách copy topic cuối cùng đè lên vị trí hiện tại
                            strcpy(clients[i].topics[j], clients[i].topics[clients[i].topic_count - 1]);
                            clients[i].topic_count--;
                            found = 1;
                            printf("-> Client FD %d huy dang ky topic: [%s]\n", clients[i].fd, topic);
                            send(clients[i].fd, "OK UNSUB\n", 9, 0);
                            break;
                        }
                    }
                    if (!found) {
                        send(clients[i].fd, "ERROR: Chua dang ky topic nay\n", 30, 0);
                    }
                }
                
                // CHỨC NĂNG 3: Client gửi PUB <topic> <msg>
                else if (sscanf(buf, "PUB %63s %[^\n]", topic, msg) == 2) {
                    printf("-> Client FD %d gui vao topic [%s]: %s\n", clients[i].fd, topic, msg);
                    
                    char forward_msg[BUF_SIZE + 100];
                    snprintf(forward_msg, sizeof(forward_msg), "[%s] %s\n", topic, msg);
                    int msg_len = strlen(forward_msg);
                    
                    // Định tuyến: Tìm tất cả client có đăng ký topic này và gửi đi
                    int sent_count = 0;
                    for (int j = 1; j < nfds; j++) {
                        if (j == i) continue; // Không gửi lại cho chính người PUB (tùy chọn)
                        
                        for (int k = 0; k < clients[j].topic_count; k++) {
                            if (strcmp(clients[j].topics[k], topic) == 0) {
                                send(clients[j].fd, forward_msg, msg_len, 0);
                                sent_count++;
                                break; // Đã gửi cho client này thì chuyển sang client tiếp theo
                            }
                        }
                    }
                    printf("   (Da chuyen tiep cho %d clients)\n", sent_count);
                    send(clients[i].fd, "OK PUB\n", 7, 0); // Phản hồi lại cho người gửi
                } 
                
                // NẾU NHẬP SAI LỆNH
                else {
                    char *err = "Lenh khong hop le. Dung: SUB <topic>, UNSUB <topic> hoac PUB <topic> <msg>\n";
                    send(fds[i].fd, err, strlen(err), 0);
                }
            }
        }
    }

    close(listener);
    return 0;
}