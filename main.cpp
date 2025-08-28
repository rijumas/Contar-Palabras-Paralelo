#include <iostream>
#include <fstream>
#include <unordered_map>
#include <vector>
#include <thread>
#include <mutex>
#include <string>
#include <chrono>
#include <algorithm>
#include <cctype>
#include <atomic>

struct WordInfo {
    uint32_t count = 0;
    std::vector<uint64_t> positions;
    
    void addPosition(uint64_t pos) {
        count++;
        positions.push_back(pos);
    }
};

class TextProcessor {
private:
    std::unordered_map<std::string, WordInfo> globalMap;
    std::mutex mapMutex;
    std::atomic<uint64_t> globalWordIndex{1};

    
    bool isSeparator(char c) {
        return std::isspace(c) || std::ispunct(c);
    }
    
    // Función para verificar si un carácter es una letra válida
    bool isValidLetter(char c) {
        return std::isalpha(c);
    }
    
    // Función para verificar si una cadena es una palabra válida (solo letras)
    bool isValidWord(const std::string& word) {
        if (word.empty()) return false;
        
        for (char c : word) {
            if (!isValidLetter(c)) {
                return false;
            }
        }
        return true;
    }
    
    void processChunk(const std::vector<char>& buffer, size_t start, size_t end, 
                     uint64_t baseOffset) {
        std::unordered_map<std::string, WordInfo> localMap;
        
        // Ajustar límites para no cortar palabras
        while (start > 0 && start < buffer.size() && !isSeparator(buffer[start - 1])) {
            start++;
        }
        
        while (end < buffer.size() && !isSeparator(buffer[end])) {
            end++;
        }
        
        size_t wordStart = 0;
        bool inWord = false;
        
        for (size_t i = start; i <= end && i < buffer.size(); ++i) {
            bool isEnd = (i == end) || (i >= buffer.size());
            bool isSep = isEnd || isSeparator(buffer[i]);
            
            if (!inWord && !isSep) {
                wordStart = i;
                inWord = true;
            }
            else if (inWord && isSep) {
                if (i > wordStart) {
                    std::string word(buffer.data() + wordStart, i - wordStart);
                    
                    // Solo procesar si es una palabra válida (solo letras)
                    if (isValidWord(word)) {
                        // Normalizar a minúsculas
                        std::transform(word.begin(), word.end(), word.begin(), 
                                     [](char c) { return std::tolower(c); });
                        
                        uint64_t wordIndex = globalWordIndex.fetch_add(1, std::memory_order_relaxed);
                        localMap[word].addPosition(wordIndex);
                    }
                }
                inWord = false;
            }
        }
        
        // Merger con mapa global
        std::lock_guard<std::mutex> lock(mapMutex);
        for (auto& [word, info] : localMap) {
            auto& globalInfo = globalMap[word];
            globalInfo.count += info.count;
            globalInfo.positions.insert(globalInfo.positions.end(),
                                      info.positions.begin(), 
                                      info.positions.end());
        }
    }
    
public:
    void processFile(const std::string& filename) {
        auto start = std::chrono::high_resolution_clock::now();
        
        std::ifstream file(filename, std::ios::binary | std::ios::ate);
        if (!file) {
            throw std::runtime_error("No se puede abrir el archivo: " + filename);
        }
        
        size_t fileSize = file.tellg();
        file.seekg(0);
        
        std::cout << "Procesando archivo de " << fileSize / (1024*1024) << " MB..." << std::endl;
        
        const size_t CHUNK_SIZE = 128 * 1024 * 1024; // 128 MB por chunk
        
        // Determinar número de threads
        unsigned int numThreads = std::thread::hardware_concurrency();
        if (numThreads == 0) numThreads = 4;
        
        // Limitar threads para evitar usar demasiada RAM
        if (numThreads > 8) numThreads = 8;
        
        std::cout << "Usando " << numThreads << " threads" << std::endl;
        
        size_t totalProcessed = 0;
        uint64_t globalOffset = 0;
        
        while (totalProcessed < fileSize) {
            size_t remainingSize = fileSize - totalProcessed;
            size_t currentChunkSize = std::min(CHUNK_SIZE, remainingSize);
            
            // Leer chunk principal
            std::vector<char> buffer(currentChunkSize + 10000); // Extra para palabras cortadas
            file.read(buffer.data(), currentChunkSize);
            
            if (!file && !file.eof()) {
                throw std::runtime_error("Error leyendo archivo");
            }
            
            size_t actualRead = file.gcount();
            
            // Leer extra para no cortar palabras (excepto en el último chunk)
            if (totalProcessed + actualRead < fileSize) {
                size_t extra = 0;
                while (extra < 10000 && totalProcessed + actualRead + extra < fileSize) {
                    char c;
                    file.read(&c, 1);
                    if (!file.good() && !file.eof()) break;
                    if (file.gcount() != 1) break;
                    buffer[actualRead + extra] = c;
                    extra++;
                    if (isSeparator(c)) break;
                }
                actualRead += extra;
            }
            
            buffer.resize(actualRead);
            
            // Procesar con threads
            std::vector<std::thread> threads;
            size_t chunkPerThread = actualRead / numThreads;
            
            for (unsigned int i = 0; i < numThreads; ++i) {
                size_t threadStart = i * chunkPerThread;
                size_t threadEnd = (i == numThreads - 1) ? actualRead : (i + 1) * chunkPerThread;
                
                threads.emplace_back(&TextProcessor::processChunk, this,
                                   std::cref(buffer), threadStart, threadEnd, globalOffset);
            }
            
            // Esperar threads
            for (auto& t : threads) {
                t.join();
            }
            
            totalProcessed += currentChunkSize;
            globalOffset += currentChunkSize;
            
            // Mostrar progreso
            int progress = static_cast<int>((totalProcessed * 100) / fileSize);
            std::cout << "Progreso: " << progress << "%" << std::endl;
        }
        
        auto end = std::chrono::high_resolution_clock::now();
        auto duration = std::chrono::duration_cast<std::chrono::milliseconds>(end - start);
        
        std::cout << "Procesamiento completado en " << duration.count() << " ms" << std::endl;
        std::cout << "Palabras únicas encontradas: " << globalMap.size() << std::endl;
    }
    
    void saveResults(const std::string& outputFile) {
        std::cout << "Guardando resultados..." << std::endl;
        
        std::ofstream out(outputFile);
        if (!out) {
            throw std::runtime_error("No se puede crear archivo de salida: " + outputFile);
        }
        
        // Convertir a vector para ordenar
        std::vector<std::pair<std::string, WordInfo*>> sortedWords;
        sortedWords.reserve(globalMap.size());
        
        for (auto& [word, info] : globalMap) {
            sortedWords.emplace_back(word, &info);
        }
        
        // Ordenar alfabéticamente
        std::sort(sortedWords.begin(), sortedWords.end());
        
        // Escribir resultados
        for (const auto& [word, info] : sortedWords) {
            out << word << " " << info->count;
            for (uint64_t pos : info->positions) {
                out << " " << pos;
            }
            out << "\n";
        }
        
        std::cout << "Resultados guardados en: " << outputFile << std::endl;
    }
    
    void showStats() {
        if (globalMap.empty()) return;
        
        uint64_t totalWords = 0;
        uint32_t maxCount = 0;
        std::string mostFrequent;
        
        for (const auto& [word, info] : globalMap) {
            totalWords += info.count;
            if (info.count > maxCount) {
                maxCount = info.count;
                mostFrequent = word;
            }
        }
        
        std::cout << "\n=== ESTADÍSTICAS ===" << std::endl;
        std::cout << "Palabras únicas: " << globalMap.size() << std::endl;
        std::cout << "Total de palabras: " << totalWords << std::endl;
        std::cout << "Palabra más frecuente: '" << mostFrequent 
                  << "' (" << maxCount << " veces)" << std::endl;
    }
    
    // Función para mostrar TODAS las palabras con formato completo
    void showAllResults() {
        if (globalMap.empty()) {
            std::cout << "No se encontraron palabras." << std::endl;
            return;
        }
        
        std::cout << "\n=== TODAS LAS PALABRAS ENCONTRADAS ===" << std::endl;
        std::cout << "Formato: palabra cantidad posición1 posición2 ..." << std::endl;
        std::cout << "(Solo se muestran palabras que contienen únicamente letras)" << std::endl;
        std::cout << "----------------------------------------" << std::endl;
        
        // Convertir a vector para ordenar alfabéticamente
        std::vector<std::pair<std::string, WordInfo*>> sortedWords;
        sortedWords.reserve(globalMap.size());
        
        for (auto& [word, info] : globalMap) {
            sortedWords.emplace_back(word, &info);
        }
        
        // Ordenar alfabéticamente
        std::sort(sortedWords.begin(), sortedWords.end());
        
        // Mostrar TODAS las palabras con formato completo
        for (const auto& [word, info] : sortedWords) {
            std::cout << word << " " << info->count;
            
            // Mostrar TODAS las posiciones (no limitar)
            for (uint64_t pos : info->positions) {
                std::cout << " " << pos;
            }
            std::cout << std::endl;
        }
        
        std::cout << "----------------------------------------" << std::endl;
        std::cout << "Total: " << sortedWords.size() << " palabras únicas mostradas" << std::endl;
    }
    
    // Función para mostrar muestra de resultados (para archivos muy grandes)
    void showSample(int limit = 10) {
        std::cout << "\n=== MUESTRA DE RESULTADOS (primeras " << limit << " palabras) ===" << std::endl;
        
        std::vector<std::pair<std::string, WordInfo*>> sortedWords;
        for (auto& [word, info] : globalMap) {
            sortedWords.emplace_back(word, &info);
        }
        
        std::sort(sortedWords.begin(), sortedWords.end());
        
        int count = 0;
        for (const auto& [word, info] : sortedWords) {
            if (count >= limit) break;
            
            std::cout << word << " " << info->count;
            
            // Mostrar solo las primeras posiciones si hay muchas
            int posLimit = std::min(5, static_cast<int>(info->positions.size()));
            for (int i = 0; i < posLimit; ++i) {
                std::cout << " " << info->positions[i];
            }
            if (info->positions.size() > 5) {
                std::cout << " ...";
            }
            std::cout << std::endl;
            count++;
        }
    }
};

int main(int argc, char* argv[]) {
    if (argc != 2) {
        std::cout << "Uso: " << argv[0] << " <archivo_de_texto>" << std::endl;
        std::cout << "Ejemplo: " << argv[0] << " mi_archivo.txt" << std::endl;
        return 1;
    }
    
    try {
        TextProcessor processor;
        
        std::cout << "Iniciando procesamiento de: " << argv[1] << std::endl;
        
        // Procesar archivo
        processor.processFile(argv[1]);
        
        // Mostrar estadísticas
        processor.showStats();
        
        // Mostrar TODAS las palabras encontradas
        std::cout << "\n¿Desea ver todas las palabras en pantalla? (s/n): ";
        std::string choice;
        std::getline(std::cin, choice);
        
        if (choice == "s" || choice == "S" || choice == "si" || choice == "SI") {
            processor.showAllResults();
        } else {
            // Mostrar solo una muestra
            processor.showSample(10);
            std::cout << "\n(Use 's' para ver todas las palabras la próxima vez)" << std::endl;
        }
        
        // Guardar resultados completos
        std::string outputFile = std::string(argv[1]) + "_results.txt";
        processor.saveResults(outputFile);
        
    } catch (const std::exception& e) {
        std::cerr << "Error: " << e.what() << std::endl;
        return 1;
    }
    
    std::cout << "Proceso completado exitosamente." << std::endl;
    return 0;
}