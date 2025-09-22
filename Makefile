all : unsafe_shared_ptr_test.exe

unsafe_shared_ptr_test.exe : unsafe_shared_ptr_test.cpp unsafe_shared_ptr.h
	${CXX} -o $@ unsafe_shared_ptr_test.cpp -g -Wall

clean:
	rm -f *.o
	rm -f *.exe
