import os
import time
import socket
import struct
import threading
import chromadb
from chromadb.utils import embedding_functions
from watchdog.observers import Observer
from watchdog.events import FileSystemEventHandler
import tree_sitter
import tree_sitter_cpp
from tree_sitter import Query, QueryCursor
CHROMA_SOCK_PATH = "/tmp/chroma_rag.sock"

# ================= AST 全局初始化 =================
CPP_LANGUAGE = tree_sitter.Language(tree_sitter_cpp.language())
parser = tree_sitter.Parser(CPP_LANGUAGE)

# 核心查询语法：提取所有的类和函数
AST_QUERY = CPP_LANGUAGE.query("""
    (class_specifier) @class
    (function_definition) @function
""")
# ==================================================

class CodeKnowledgeBase:
    def __init__(self, db_path="./chroma_db"):
        self.client = chromadb.PersistentClient(path=db_path)
        self.embedding_fn = embedding_functions.SentenceTransformerEmbeddingFunction(
            model_name="/home/dministrator/myPro_c/llm_workspace/models/bge-small-local"
        )
        self.collection = self.client.get_or_create_collection(
            name="gateway_code", embedding_function=self.embedding_fn
        )
        print(f"[ChromaDB] 知识库已就绪，当前持有 {self.collection.count()} 个代码块")

    def upsert_file(self, filepath):
        if not os.path.exists(filepath): return
        try:
            with open(filepath, 'r', encoding='utf-8') as f:
                content = f.read()
        except Exception as e:
            print(f"[ChromaDB] 读取失败 {filepath}: {e}")
            return
            
        if not content.strip(): return

        # 1. 解析 AST 语法树
        tree = parser.parse(content.encode('utf-8'))
        cursor = QueryCursor(AST_QUERY)
        captures = cursor.captures(tree.root_node)

        nodes_to_process = []
        if isinstance(captures, dict):
            for tag, nodes in captures.items():
                for node in nodes: nodes_to_process.append((tag, node))
        else:
            nodes_to_process = captures

        documents = []
        metadatas = []
        ids = []

        # 2. 遍历提取语义块
        for i, (tag, node) in enumerate(nodes_to_process):
            chunk_text = node.text.decode('utf-8')
            if len(chunk_text.strip()) < 20: continue # 过滤极小片段

            start_line = node.start_point[0] + 1
            end_line = node.end_point[0] + 1
            
            documents.append(chunk_text)
            metadatas.append({
                "filepath": filepath,
                "block_type": tag,
                "start_line": start_line,
                "end_line": end_line
            })
            # 唯一 ID：文件路径_类型_起始行号
            ids.append(f"{filepath}_{tag}_{start_line}")

        if documents:
            # 【优化】在插入新代码前，先删掉这个文件以前的旧块，防止行号变动产生垃圾重复数据
            try:
                self.collection.delete(where={"filepath": filepath})
            except Exception:
                pass
                
            self.collection.upsert(ids=ids, documents=documents, metadatas=metadatas)
            print(f"[ChromaDB] AST 入库成功: {filepath} ({len(documents)} 个精确语义块)")
        else:
            print(f"[ChromaDB] ⚠️ 未提取到函数/类 (或只是声明): {filepath}")

    def search_code(self, query, top_k=3): # 语义块较小，建议 top_k 调大到 3
        if self.collection.count() == 0: return "【知识库为空】"
        res = self.collection.query(query_texts=[query], n_results=min(top_k, self.collection.count()))
        
        context = ""
        for i, doc in enumerate(res["documents"][0]):
            meta = res["metadatas"][0][i]
            filepath = meta.get("filepath", "Unknown")
            block_type = meta.get("block_type", "unknown")
            start_line = meta.get("start_line", "?")
            end_line = meta.get("end_line", "?")
            
            # 【展示优化】把行号和类型打印给 C++ 的大模型看，极其有助于根因推演
            context += f"------------------------\n"
            context += f"【文件: {filepath} | 类型: {block_type} | 行号: L{start_line}-L{end_line}】\n"
            context += f"{doc}\n"
        return context

class SourceCodeHandler(FileSystemEventHandler):
    def __init__(self, kb): self.kb = kb
    def on_modified(self, event):
        if event.is_directory or not event.src_path.endswith(('.cpp', '.hpp', '.h', '.c')): return
        self.kb.upsert_file(os.path.abspath(event.src_path))

def start_uds_server(kb):
    """启动 UDS 服务端，专门等 C++ 来查代码"""
    if os.path.exists(CHROMA_SOCK_PATH): os.remove(CHROMA_SOCK_PATH)
    server = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    server.bind(CHROMA_SOCK_PATH)
    server.listen(5)
    print(f"[IPC Server] 正在监听 C++ 的检索请求: {CHROMA_SOCK_PATH}")
    
    while True:
        try:
            conn, _ = server.accept()
            len_data = conn.recv(4)
            if len_data:
                q_len = struct.unpack('<I', len_data)[0]
                query = conn.recv(q_len).decode('utf-8')
                
                context = kb.search_code(query)
                
                print("\n========== [DEBUG] AST 检索出的精确语义块 ==========")
                print(context if context else "【什么都没查到】")
                print("====================================================\n")
                
                resp_bytes = context.encode('utf-8')
                conn.sendall(struct.pack('<I', len(resp_bytes)))
                conn.sendall(resp_bytes)
            conn.close()
        except Exception as e:
            print(f"[IPC Server] 请求处理异常: {e}")

if __name__ == "__main__":
    src_dir = "./src"
    kb = CodeKnowledgeBase()
    
    # 首次启动的全量建库逻辑
    if kb.collection.count() == 0:
        print(f"[*] 检测到知识库为空，正在使用 AST 对 {os.path.abspath(src_dir)} 进行首次语义建库...")
        for root, dirs, files in os.walk(src_dir):
            for file in files:
                if file.endswith(('.cpp', '.hpp', '.h', '.c')):
                    kb.upsert_file(os.path.join(root, file))
        print(f"[*] 全量建库完成！当前总计持有 {kb.collection.count()} 个精确语义块。")
    
    # 1. 开启 UDS 监听线程
    threading.Thread(target=start_uds_server, args=(kb,), daemon=True).start()
    
    # 2. 启动 Watchdog
    observer = Observer()
    observer.schedule(SourceCodeHandler(kb), path=src_dir, recursive=True)
    observer.start()
    print(f"🚀 Watchdog 已启动，精确监控目录: {os.path.abspath(src_dir)}")
    
    try:
        while True: time.sleep(1)
    except KeyboardInterrupt:
        observer.stop()
    observer.join()