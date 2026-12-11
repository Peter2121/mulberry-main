/*
    Copyright (c) 2007 Cyrus Daboo. All rights reserved.
    
    Licensed under the Apache License, Version 2.0 (the "License");
    you may not use this file except in compliance with the License.
    You may obtain a copy of the License at
    
        http://www.apache.org/licenses/LICENSE-2.0
    
    Unless required by applicable law or agreed to in writing, software
    distributed under the License is distributed on an "AS IS" BASIS,
    WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
    See the License for the specific language governing permissions and
    limitations under the License.
*/

#include <iostream>
#include <string>
#include <fstream>

using namespace std;

bool doIcon(const string& resid, const string& filename );

int main()
{
  string resid, filename, restype, discardable;
  int status = 0;
  // The licence of the generated file, as in the one kept in the repository
  cout << "/*" << endl;
  cout << "    Copyright (c) 2007 Cyrus Daboo. All rights reserved." << endl;
  cout << "    " << endl;
  cout << "    Licensed under the Apache License, Version 2.0 (the \"License\");" << endl;
  cout << "    you may not use this file except in compliance with the License." << endl;
  cout << "    You may obtain a copy of the License at" << endl;
  cout << "    " << endl;
  cout << "        http://www.apache.org/licenses/LICENSE-2.0" << endl;
  cout << "    " << endl;
  cout << "    Unless required by applicable law or agreed to in writing, software" << endl;
  cout << "    distributed under the License is distributed on an \"AS IS\" BASIS," << endl;
  cout << "    WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied." << endl;
  cout << "    See the License for the specific language governing permissions and" << endl;
  cout << "    limitations under the License." << endl;
  cout << "*/" << endl;
  cout << "" << endl;
  cout << "#include <JXPM.h>" << endl;

  cin >> resid >> restype >> discardable >> filename;
  while (!cin.eof()) {
    if (restype == "ICON") {
      if (!doIcon(resid, filename))
        status = 1;
    } else {
      cerr << "Unknown restype (" << restype << " for Resource " << resid << endl;
      status = 1;
    }
    cin >> resid >> restype >> discardable >> filename;
  }
  // A missing image fails the build (it used to be left out silently)
  return status;
}

bool doIcon(const string& resid, const string& filename )
{
  ifstream xpmfile(filename.c_str());
  if (!xpmfile.good()) {
    cerr << "Couldn't open " <<'"'<< filename <<'"'<< endl;
    return false;
  }
  string iconname =  resid.substr(2, resid.length() - 2);
  cout << "AddGlobalResource(" << resid << ", " << iconname << ");" << endl;
  return true;
}
